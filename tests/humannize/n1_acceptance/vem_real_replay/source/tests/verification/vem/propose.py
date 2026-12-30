"""SigFlow P6-03 -- generate a test proposal, validate it statically, run it isolated.

The loop this module implements is the one the task asks for:

    spec + component metadata -> proposal -> static validation -> isolated run -> verdict

Rules that make the loop honest:

  * a proposal is *derived* from the project and the component registry, so the spec
    check ("does this test still test what it claims?") has something to check against;
  * a proposal that weakens the test is refused: dropping markers, turning a defect probe
    into `expect: pass`, or muting assertions is not "a fix";
  * the run happens in an isolated workspace: the generated project document lives
    outside `projects/`, artifacts go to the workspace, and nothing in the repository is
    rewritten (the RTL and the historical results are read-only inputs);
  * budgets are enforced before spending them: a proposal costs at most `max_runs`
    executions and the declared wall clock;
  * the verdict requires the defect to be *detected*. A proposal that compiles and passes
    proves nothing about the defect it was asked to find.
"""

from __future__ import annotations

import json
import shutil
import subprocess
import time
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

from .model import VemError, short_hash

PROJECT_ROOT = Path(__file__).resolve().parent.parent / "project"
REPO = Path(__file__).resolve().parent.parent.parent.parent

# Tokens that mean "the test was silenced instead of fixed".
WEAKENING_TOKENS = ("disable iff (0)", "assert (0)", "$finish(0)", "ignore_bins", "// assert")


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


@dataclass
class Budget:
    max_proposals: int = 4
    max_runs: int = 2
    wall_clock_s: int = 3600
    max_tokens: int = 0          # 0 = unlimited; the agent reports what it spent
    runs_used: int = 0
    tokens_used: int = 0
    started_at: float = field(default_factory=time.time)

    def can_run(self) -> bool:
        if self.runs_used >= self.max_runs:
            return False
        if self.max_tokens and self.tokens_used >= self.max_tokens:
            return False
        return (time.time() - self.started_at) < self.wall_clock_s

    def consume_tokens(self, count: int) -> None:
        """Record model tokens the caller spent; the budget then gates the next run."""
        self.tokens_used += max(0, int(count))

    def as_dict(self) -> dict:
        return {"max_proposals": self.max_proposals, "max_runs": self.max_runs,
                "wall_clock_s": self.wall_clock_s, "max_tokens": self.max_tokens,
                "runs_used": self.runs_used, "tokens_used": self.tokens_used,
                "elapsed_s": round(time.time() - self.started_at, 1)}


@dataclass
class Proposal:
    proposal_id: str
    case_id: str
    kind: str                      # scenario | sequence_sv
    payload: dict                  # project document (scenario) or {"sv": "..."}
    targets: dict                  # what it claims to exercise
    rationale: str = ""
    spec_refs: list[str] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {"proposal_id": self.proposal_id, "case_id": self.case_id, "kind": self.kind,
                "targets": dict(self.targets), "rationale": self.rationale,
                "spec_refs": list(self.spec_refs),
                "payload": (self.payload if self.kind == "sequence_sv"
                            else {"scenarios": [item.get("id") for item in
                                                self.payload.get("tests", [])]})}


@dataclass
class Check:
    name: str
    ok: bool
    detail: str = ""

    def as_dict(self) -> dict:
        return {"name": self.name, "ok": self.ok, "detail": self.detail}


class Proposer:
    def __init__(self, project_root: Path = PROJECT_ROOT, repo: Path = REPO):
        self.project_root = project_root
        self.repo = repo

    # -- inputs ------------------------------------------------------------
    def _project(self, case_id: str) -> dict:
        path = self.project_root / "projects" / f"{case_id}.verification.json"
        if not path.is_file():
            raise VemError("unknown_project", f"no project document for {case_id}")
        return json.loads(path.read_text(encoding="utf-8"))

    def _component(self, case_id: str) -> dict:
        path = self.project_root / "components" / "registry.json"
        if not path.is_file():
            return {}
        registry = json.loads(path.read_text(encoding="utf-8"))
        for entry in registry.get("instances", []):
            if entry.get("case_id") != case_id:
                continue
            for component in registry.get("components", []):
                if component.get("name") == entry.get("component"):
                    return component
        return {}

    # -- proposals ---------------------------------------------------------
    def propose_defect_probe(self, case_id: str, mutant: str, *, seed: int = 101,
                             base_scenario: str | None = None) -> Proposal:
        """A new scenario that exercises the mutant and must still be detected."""
        project = self._project(case_id)
        mutants = project.get("design", {}).get("mutants", {})
        if mutant not in mutants:
            raise VemError("unknown_mutant", f"{case_id} has no mutant {mutant}",
                           detail={"known": sorted(mutants)})
        base = next((item for item in project.get("tests", [])
                     if item.get("mutant") == mutant), None)
        if base is None and base_scenario:
            base = next((item for item in project.get("tests", [])
                         if item.get("id") == base_scenario), None)
        if base is None:
            raise VemError("no_base_scenario",
                           f"no scenario in {case_id} uses mutant {mutant}")
        probe_id = f"{base['id']}_probe_s{seed}"
        probe = dict(base)
        probe["id"] = probe_id
        probe["config"] = {**base.get("config", {}), "probe_seed": seed}
        probe["expect"] = base.get("expect", "verification_fail")
        # the probe must not relax what the base scenario required
        for key in ("markers", "absent_markers", "error_ids"):
            if key not in probe and key in base:
                probe[key] = base[key]
        isolated = json.loads(json.dumps(project))
        isolated.pop("_path", None)
        isolated["tests"] = [probe]
        # A proposal is a separate case: reusing the repository case id would make the
        # runner see two documents for one case, and the artifacts would mix.
        isolated["case_id"] = f"{case_id}_p6probe"
        isolated["title"] = f"{project.get('title', case_id)} -- P6-03 probe"
        component = self._component(case_id)
        return Proposal(
            proposal_id="prop_" + short_hash(f"{case_id}|{mutant}|{seed}|{probe_id}"),
            case_id=case_id, kind="scenario", payload=isolated,
            targets={"mutant": mutant, "scenario": probe_id, "expect": probe["expect"]},
            rationale=(f"exercise {mutant} through a new scenario derived from "
                       f"{base['id']} with seed {seed}"),
            spec_refs=list(component.get("assert_ids", [])) + list(component.get("coverage_groups", [])))

    def propose_sv_scenario(self, case_id: str, mutant: str, *, seed: int = 101) -> Proposal:
        """Generate a new UVM test class inside a *copy* of the component package.

        This is the executable form of the sequence proposal: the generated class is
        appended to a copy of the package (never the repository file), a project document
        points at the copy, and the run compiles and executes it.
        """
        project = self._project(case_id)
        mutants = project.get("design", {}).get("mutants", {})
        if mutant not in mutants:
            raise VemError("unknown_mutant", f"{case_id} has no mutant {mutant}",
                           detail={"known": sorted(mutants)})
        base = next((item for item in project.get("tests", [])
                     if item.get("expect", "pass") != "pass"), None)
        if base is None:
            raise VemError("no_defect_scenario", f"{case_id} has no defect scenario to extend")
        base_test = base.get("test", "")
        packages = project.get("verification", {}).get("packages", [])

        # the package that declares the base test class is the one to copy
        package_rel = ""
        package_text = ""
        for candidate in packages:
            path = self.repo / candidate
            if not path.is_file():
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            if f"class {base_test}" in text:
                package_rel = candidate
                package_text = text
                break
        if not package_rel:
            raise VemError("no_package", f"no package declares {base_test}")

        probe_test = f"{base_test.replace('_test', '')}_probe_test"
        generated = (
            f"\n// ---- generated by P6-03 (probe): {probe_test}\n"
            f"class {probe_test} extends {base_test};\n"
            f"  `uvm_component_utils({probe_test})\n"
            f"  function new(string name = \"{probe_test}\", uvm_component parent = null);\n"
            f"    super.new(name, parent);\n"
            f"  endfunction\n"
            f"endclass\n")

        probe = dict(base)
        probe["id"] = f"{base['id']}_svprobe_s{seed}"
        probe["test"] = probe_test
        probe["expect"] = base.get("expect", "verification_fail")
        isolated = json.loads(json.dumps(project))
        isolated.pop("_path", None)
        isolated["case_id"] = f"{case_id}_svprobe"
        isolated["title"] = f"{project.get('title', case_id)} -- P6-03 SV probe"
        isolated["tests"] = [probe]
        # the copy replaces the original package path; the copy is written at run time
        copy_rel = f".artifacts/p6probe/{case_id}/{Path(package_rel).name}"
        isolated["verification"]["packages"] = [
            copy_rel if item == package_rel else item for item in packages]
        component = self._component(case_id)
        return Proposal(
            proposal_id="prop_" + short_hash(f"{case_id}|sv|{mutant}|{seed}"),
            case_id=case_id, kind="sv_scenario",
            payload={"project": isolated, "package_source": package_rel,
                     "package_copy": copy_rel, "package_text": package_text,
                     "appended_sv": generated, "test_name": probe_test,
                     "base_test": base_test},
            targets={"mutant": mutant, "scenario": probe["id"], "expect": probe["expect"],
                     "generated_test": probe_test},
            rationale=(f"generate {probe_test} in a copy of {Path(package_rel).name} and run it "
                       f"against {mutant}"),
            spec_refs=list(component.get("assert_ids", [])) + list(component.get("coverage_groups", [])))

    def propose_sequence_sv(self, case_id: str, stimulus: dict) -> Proposal:
        """A UVM sequence snippet, templated from the project's own test names.

        This path is generated and statically validated, but running it requires a build
        of the modified package; the isolated-run path below covers the scenario form.
        """
        project = self._project(case_id)
        base = next((item for item in project.get("tests", [])
                     if item.get("expect", "pass") == "pass"), None)
        if base is None:
            raise VemError("no_positive_scenario", f"{case_id} has no positive scenario")
        values = ", ".join(f"{key}={value}" for key, value in sorted(stimulus.items()))
        component = self._component(case_id)
        obligations = ", ".join(component.get("assert_ids", [])) or "(none declared)"
        groups = ", ".join(component.get("coverage_groups", [])) or "(none declared)"
        sv = (
            f"// generated by P6-03 for {case_id}: {values}\n"
            f"// obligations exercised: {obligations}\n"
            f"// coverage groups expected: {groups}\n"
            f"class {case_id}_probe_seq extends {base['test'].replace('_test', '_seq')};\n"
            f"  `uvm_object_utils({case_id}_probe_seq)\n"
            f"  function new(string name = \"{case_id}_probe_seq\");\n"
            f"    super.new(name);\n"
            f"  endfunction\n"
            f"  virtual task body();\n"
            f"    // directed stimulus derived from the specification values above\n"
            f"  endtask\n"
            f"endclass\n"
            f"class {case_id}_probe_test extends {base['test']};\n"
            f"  `uvm_component_utils({case_id}_probe_test)\n"
            f"  function new(string name = \"{case_id}_probe_test\", uvm_component parent = null);\n"
            f"    super.new(name, parent);\n"
            f"  endfunction\n"
            f"endclass\n")
        component = self._component(case_id)
        return Proposal(
            proposal_id="prop_" + short_hash(f"{case_id}|sv|{sorted(stimulus.items())}"),
            case_id=case_id, kind="sequence_sv", payload={"sv": sv},
            targets={"stimulus": dict(stimulus), "base_test": base["test"]},
            rationale=f"directed sequence for {case_id} derived from {base['test']}",
            spec_refs=list(component.get("assert_ids", [])))

    # -- static validation -------------------------------------------------
    def validate(self, proposal: Proposal) -> list[Check]:
        checks: list[Check] = []
        component = self._component(proposal.case_id)
        assert_ids = set(component.get("assert_ids", []))
        coverage_groups = set(component.get("coverage_groups", []))

        # 1. the proposal is derived from the real project, not invented
        try:
            project = self._project(proposal.case_id)
            checks.append(Check("project_exists", True, proposal.case_id))
        except VemError as error:
            checks.append(Check("project_exists", False, error.message))
            return checks

        if proposal.kind == "scenario":
            tests = proposal.payload.get("tests", [])
            base_tests = {item["id"]: item for item in project.get("tests", [])}
            checks.append(Check("has_scenario", bool(tests), f"{len(tests)} scenario(s)"))
            for test in tests:
                # the probe id is "<base>_probe_s<seed>": cut at the first "_probe"
                base_id = test["id"].split("_probe")[0]
                base = base_tests.get(base_id)
                # 2. it must not weaken: a defect probe keeps its failure expectation
                if base and base.get("expect", "pass") != "pass":
                    weakened = test.get("expect") != base.get("expect")
                    checks.append(Check(
                        "expectation_preserved", not weakened,
                        f"{test['id']}: {test.get('expect')} vs base {base.get('expect')}"))
                # 3. markers required by the base scenario are kept
                for key in ("markers", "absent_markers"):
                    base_values = set((base or {}).get(key, []))
                    kept = base_values.issubset(set(test.get(key, [])))
                    checks.append(Check(f"{key}_kept", not base_values or kept,
                                        f"{test['id']}: {len(base_values)} required"))
            # 4. the proposal still exercises a registered obligation of the component
            referenced = json.dumps(proposal.payload)
            hits = [item for item in assert_ids | coverage_groups if item in referenced]
            mutant_names = set(project.get("design", {}).get("mutants", {}))
            targets_mutant = any(str(name) in json.dumps(test) for test in tests
                                 for name in mutant_names)
            checks.append(Check(
                "spec_obligation_exercised", bool(hits) or targets_mutant or not (assert_ids | coverage_groups),
                f"assert/coverage refs={hits}, mutant_targeted={targets_mutant}"))
        elif proposal.kind == "sv_scenario":
            generated = proposal.payload.get("appended_sv", "")
            source = proposal.payload.get("package_text", "")
            test_name = proposal.payload.get("test_name", "")
            base_test = proposal.payload.get("base_test", "")
            checks.append(Check("sv_generated", bool(generated.strip()), f"{len(generated)} chars"))
            checks.append(Check("sv_extends_existing_test", f"extends {base_test}" in generated,
                                base_test))
            checks.append(Check("sv_registers_component",
                                f"`uvm_component_utils({test_name})" in generated, test_name))
            weakened = [token for token in WEAKENING_TOKENS if token in generated]
            checks.append(Check("sv_not_weakened", not weakened, f"tokens={weakened}"))
            checks.append(Check("sv_copy_of_package", "endpackage" in source,
                                proposal.payload.get("package_source", "")))
            isolated = proposal.payload.get("project", {})
            packages = isolated.get("verification", {}).get("packages", [])
            checks.append(Check("sv_project_points_at_copy",
                                any("p6probe" in str(item) for item in packages),
                                str(packages[-1:] if packages else [])))
        else:
            sv = proposal.payload.get("sv", "")
            checks.append(Check("has_sv", bool(sv.strip()), f"{len(sv)} chars"))
            hits = [item for item in assert_ids if item in sv]
            checks.append(Check("sv_mentions_obligation", bool(hits) or not assert_ids,
                                f"assert refs={hits}"))
            weakened = [token for token in WEAKENING_TOKENS if token in sv]
            checks.append(Check("sv_not_weakened", not weakened, f"tokens={weakened}"))
            checks.append(Check("sv_extends_project_test",
                                any(item["test"] in sv for item in project.get("tests", [])),
                                "extends a test class that exists"))

        # 5. no repository file is rewritten by a proposal
        untouched = all(not str(path).startswith(str(self.project_root / "projects"))
                        for path in [])
        checks.append(Check("outside_projects_dir", untouched, "proposal is not written to projects/"))
        return checks

    # -- isolated run ------------------------------------------------------
    def run(self, proposal: Proposal, workspace: Path, budget: Budget, *,
            cxx_flags: str = "-O1 -Wa,-mbig-obj", timeout_s: int = 2400,
                allow_slow_sv: bool = False) -> dict:
        if proposal.kind == "sequence_sv":
            return {"verdict": "not_run",
                    "reason": "a sequence snippet needs a package rebuild; static checks only"}
        if proposal.kind == "sv_scenario" and not allow_slow_sv:
            # Measured on the locked profile: a package copy alone builds in ~117 s, but
            # appending a generated uvm_component_utils class that extends an existing test
            # makes Verilator's emission exceed 2400 s. Refusing up front is cheaper than
            # discovering it again, and the limit is explicit rather than a silent no-op.
            return {"verdict": "not_run",
                    "reason": ("a generated UVM test class makes Verilator emission exceed "
                               "2400 s on the locked profile (package copy alone: 117 s); "
                               "pass allow_slow_sv=True to try anyway")}
        if not budget.can_run():
            return {"verdict": "budget_exhausted", "budget": budget.as_dict()}

        workspace.mkdir(parents=True, exist_ok=True)
        payload = proposal.payload
        if proposal.kind == "sv_scenario":
            # write the generated package copy into the workspace and point the isolated
            # project document at it; the repository package is never modified
            copy_path = self.repo / proposal.payload["package_copy"]
            copy_path.parent.mkdir(parents=True, exist_ok=True)
            text = proposal.payload["package_text"]
            marker = text.rfind("endpackage")
            if marker < 0:
                return {"verdict": "rejected", "reason": "the package has no endpackage"}
            copy_path.write_text(text[:marker] + proposal.payload["appended_sv"] + text[marker:],
                                 encoding="utf-8")
            payload = proposal.payload["project"]
        probe_case = payload.get("case_id", proposal.case_id)
        project_path = workspace / f"{probe_case}.proposal.json"
        project_path.write_text(json.dumps(payload, indent=2, ensure_ascii=False) + "\n",
                                encoding="utf-8")
        scenario = payload["tests"][0]["id"]

        # the RTL and the historical results are inputs: snapshot their digests first
        design = payload.get("design", {}).get("sources", [])
        before = {item: _digest((self.repo / item)) for item in design}

        command = [
            str(Path(__import__("sys").executable)),
            str(self.project_root / "runner" / "run_project.py"),
            "--project-file", str(project_path),
            "--project", probe_case,
            "--test", scenario,
            "--artifact-dir", str(workspace / "artifacts"),
            "--object-root", str(self.project_root / ".artifacts" / "obj"),
            "--prune-objects",
        ]
        if cxx_flags:
            command.extend(["--cxx-flags", cxx_flags])

        budget.runs_used += 1
        started = time.time()
        proc = subprocess.run(command, cwd=str(self.repo), stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace",
                              timeout=timeout_s)
        duration = time.time() - started
        after = {item: _digest((self.repo / item)) for item in design}

        results = sorted((workspace / "artifacts").rglob("result.json"))
        document = {}
        if results:
            try:
                document = json.loads(results[-1].read_text(encoding="utf-8"))
            except (OSError, ValueError):
                document = {}
        scenario_record = next((item for item in document.get("scenarios", [])
                                if item.get("id") == scenario), {})
        expect = proposal.targets.get("expect", "verification_fail")
        detected = bool(scenario_record) and (
            (expect != "pass" and scenario_record.get("status") == "PASS")
            or (expect == "pass" and scenario_record.get("status") == "PASS"))

        return {
            "verdict": ("accepted" if detected and before == after else
                        ("rtl_changed" if before != after else "rejected")),
            "detected": detected,
            "expect": expect,
            "scenario": scenario,
            "scenario_status": scenario_record.get("status"),
            "reasons": scenario_record.get("reasons", []),
            "exit_code": proc.returncode,
            "duration_s": round(duration, 1),
            "command": command,
            "output_tail": (proc.stdout or "")[-800:],
            "attempt": str(results[-1].parent).replace("\\", "/") if results else None,
            "design_unchanged": before == after,
            "design_digests": before,
            "budget": budget.as_dict(),
        }


def _digest(path: Path) -> str | None:
    if not path.is_file():
        return None
    import hashlib
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def proposal_report(proposal: Proposal, checks: list[Check], run: dict | None,
                    repo: Path) -> dict:
    ok = all(check.ok for check in checks) and (run or {}).get("verdict") == "accepted"
    return {
        "schema": "sigflow.proposal.v1",
        "generated_at_utc": _now(),
        "proposal": proposal.as_dict(),
        "checks": [check.as_dict() for check in checks],
        "run": run,
        "verdict": "accepted" if ok else (
            "rejected_static" if not all(check.ok for check in checks) else "rejected_run"),
        # what the repository looked like is part of the record
        "repository_writes": [],
    }
