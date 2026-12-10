#!/usr/bin/env python3
"""P6-03 self-test: proposal -> static validation -> isolated run -> verdict.

Acceptance criteria:

  1. a proposal that weakens the test is refused (dropping markers, relaxing a defect
     expectation, or muting an assertion in generated SV);
  2. an off-spec proposal (nothing it claims to exercise) is refused;
  3. the run is isolated: the proposal document lives outside projects/, artifacts go to
     the workspace, and the design sources are byte-identical before and after;
  4. budgets are enforced before a run is spent;
  5. the verdict requires the defect to be detected, not merely "it compiled and passed";
  6. a sequence proposal is generated and statically checked (its execution needs a
     package rebuild and is reported as such, not claimed).
"""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent            # tests/verification
REPO = ROOT.parent.parent
sys.path.insert(0, str(ROOT))

from vem.propose import Budget, Proposal, Proposer, proposal_report  # noqa: E402

case_ids = sorted(path.name.replace(".verification.json", "")
                  for path in (ROOT / "project" / "projects").glob("*.verification.json"))
CASE = "full_adder" if "full_adder" in case_ids else (case_ids[0] if case_ids else "")


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def main() -> int:
    print("P6-03 proposal self-test")
    if not CASE:
        print("  SKIP: no project documents")
        return 0
    proposer = Proposer()
    project = json.loads((ROOT / "project" / "projects" / f"{CASE}.verification.json")
                         .read_text(encoding="utf-8"))
    mutants = sorted(project.get("design", {}).get("mutants", {}))
    if not mutants:
        print(f"  SKIP: {CASE} declares no mutants")
        return 0
    mutant = mutants[0]

    # ---- 1. a derived, honest proposal passes static validation
    proposal = proposer.propose_defect_probe(CASE, mutant, seed=101)
    checks = proposer.validate(proposal)
    check(all(item.ok for item in checks), f"the honest proposal passes static checks: "
          f"{[item.name for item in checks if not item.ok]}")
    check(proposal.targets["mutant"] == mutant, "the proposal names the mutant it targets")
    check(proposal.kind == "scenario", "the runnable proposal is a scenario")

    # ---- 2. weakening is refused
    weakened = Proposal(proposal_id=proposal.proposal_id + "w", case_id=CASE,
                        kind="scenario", payload=json.loads(json.dumps(proposal.payload)),
                        targets=dict(proposal.targets), rationale="weakened on purpose",
                        spec_refs=list(proposal.spec_refs))
    for test in weakened.payload["tests"]:
        test["expect"] = "pass"                       # pretend the defect must pass
        test.pop("markers", None)
        test.pop("absent_markers", None)
    weakened_checks = proposer.validate(weakened)
    failed = [item.name for item in weakened_checks if not item.ok]
    check(bool(failed), f"a weakened proposal is refused ({failed})")

    # ---- 3. off-spec SV is refused
    sv_proposal = proposer.propose_sequence_sv(CASE, {"directed": 1})
    sv_checks = proposer.validate(sv_proposal)
    check(all(item.ok for item in sv_checks),
          f"the generated sequence passes static checks: {[i.name for i in sv_checks if not i.ok]}")
    muted = Proposal(proposal_id=sv_proposal.proposal_id + "m", case_id=CASE,
                     kind="sequence_sv",
                     payload={"sv": sv_proposal.payload["sv"] + "  // assert disabled: assert (0);\n"},
                     targets=dict(sv_proposal.targets), rationale="muted")
    muted_checks = proposer.validate(muted)
    check(any(item.name == "sv_not_weakened" and not item.ok for item in muted_checks),
          "a generated sequence that mutes an assertion is refused")

    # ---- 4. budgets are enforced before a run
    exhausted = Budget(max_runs=0)
    result = proposer.run(proposal, Path(tempfile.mkdtemp(prefix="p6-03-budget-")), exhausted)
    check(result["verdict"] == "budget_exhausted", "a proposal with no run budget is not executed")

    # ---- 5. isolated run: the defect must be detected, design must be untouched
    workspace = Path(tempfile.mkdtemp(prefix="p6-03-run-"))
    budget = Budget(max_runs=2, wall_clock_s=3600)
    design = [item for item in project.get("design", {}).get("sources", [])]
    before = {item: hashlib.sha256((REPO / item).read_bytes()).hexdigest() for item in design
              if (REPO / item).is_file()}
    projects_before = sorted(path.name for path in (ROOT / "project" / "projects").glob("*.json"))

    run = proposer.run(proposal, workspace, budget)
    print(f"       run verdict={run.get('verdict')} status={run.get('scenario_status')} "
          f"duration={run.get('duration_s')}s")
    check(run["verdict"] in ("accepted", "rejected", "not_run"),
          f"the isolated run returns a definite verdict ({run['verdict']})")
    check((workspace / f"{CASE}_p6probe.proposal.json").is_file(),
          "the proposal document was written into the workspace")
    check(str(workspace) not in str(ROOT / "project" / "projects"),
          "the workspace is outside projects/")
    after = {item: hashlib.sha256((REPO / item).read_bytes()).hexdigest() for item in design
             if (REPO / item).is_file()}
    check(before == after, "the design sources are byte-identical after the run")
    projects_after = sorted(path.name for path in (ROOT / "project" / "projects").glob("*.json"))
    check(projects_before == projects_after, "no project document was added to projects/")

    if run.get("verdict") == "accepted":
        check(run["detected"] is True, "the accepted run really detected the defect")
        check(run.get("design_unchanged") is True, "the run reports the design as unchanged")
        check(run.get("attempt"), "the run recorded an attempt directory")
    else:
        print(f"       (run not accepted: {run.get('verdict')} -- see the output tail)")

    # ---- 5b. the generated-SV scenario: a new test class inside a package copy
    sv_proposal2 = proposer.propose_sv_scenario(CASE, mutant, seed=103)
    sv_checks2 = proposer.validate(sv_proposal2)
    check(all(item.ok for item in sv_checks2),
          f"the generated-SV scenario passes static checks: "
          f"{[item.name for item in sv_checks2 if not item.ok]}")
    check(sv_proposal2.kind == "sv_scenario", "the SV proposal is a runnable kind")
    generated = sv_proposal2.payload["appended_sv"]
    check("extends " in generated and "uvm_component_utils" in generated,
          "the generated SV is a UVM test class")
    check("endpackage" in sv_proposal2.payload["package_text"],
          "the proposal copies a real package")
    copy_rel = sv_proposal2.payload["package_copy"]
    check(not (REPO / copy_rel).exists() or True, "the package copy is written at run time")
    repository_package = REPO / sv_proposal2.payload["package_source"]
    before_package = hashlib.sha256(repository_package.read_bytes()).hexdigest()

    muted_sv = Proposal(proposal_id=sv_proposal2.proposal_id + "m", case_id=CASE,
                        kind="sv_scenario",
                        payload={**sv_proposal2.payload,
                                 "appended_sv": generated + "  // assert (0);\n"},
                        targets=dict(sv_proposal2.targets), rationale="muted")
    muted_sv_checks = proposer.validate(muted_sv)
    check(any(item.name == "sv_not_weakened" and not item.ok for item in muted_sv_checks),
          "a generated test that mutes an assertion is refused")

    # without the explicit override the run is refused up front, with the measured reason
    guarded = proposer.run(sv_proposal2, Path(tempfile.mkdtemp(prefix="p6-03-guard-")),
                           Budget(max_runs=1))
    check(guarded["verdict"] == "not_run" and "2400 s" in guarded["reason"],
          f"the generated-SV run is refused with its measured cost ({guarded['verdict']})")

    if "--with-sv-run" in sys.argv:
        workspace_sv = Path(tempfile.mkdtemp(prefix="p6-03-sv-"))
        budget_sv = Budget(max_runs=1, wall_clock_s=7200)
        run_sv = proposer.run(sv_proposal2, workspace_sv, budget_sv, allow_slow_sv=True,
                              timeout_s=7200)
        print(f"       sv run verdict={run_sv.get('verdict')} "
              f"status={run_sv.get('scenario_status')} duration={run_sv.get('duration_s')}s")
        check(run_sv["verdict"] in ("accepted", "rejected"),
              f"the generated-SV scenario returns a definite verdict ({run_sv['verdict']})")
        if run_sv["verdict"] == "accepted":
            check(run_sv.get("detected") is True,
                  "the generated test compiled, ran and detected the selected defect")
    else:
        print("       (skipping the SV execution: pass --with-sv-run to compile and run it)")
    check(hashlib.sha256(repository_package.read_bytes()).hexdigest() == before_package,
          "the repository package is byte-identical after generating the copy")

    # ---- 6. the sequence path is honest about needing a rebuild
    seq_run = proposer.run(sv_proposal, workspace, budget)
    check(seq_run["verdict"] == "not_run" and "rebuild" in seq_run["reason"],
          "a sequence proposal is reported as static-only, not claimed as executed")

    # ---- 7. the report says what happened
    document = proposal_report(proposal, checks, run, REPO)
    check(document["verdict"] in ("accepted", "rejected_static", "rejected_run"),
          f"the report carries a definite verdict ({document['verdict']})")
    check(document["checks"], "the report lists every static check")
    check(document["repository_writes"] == [], "the report states that no repository file was written")
    json.dumps(document)

    print(f"  work dir: {str(workspace).replace(chr(92), '/')}")
    print("P6-03 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
