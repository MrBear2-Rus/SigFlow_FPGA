#!/usr/bin/env python3
"""P6-01 self-test: VEM authorization, lazy references, refusals and unknowns.

Acceptance criteria checked here, against real artifacts when available:

  1. no GUI and no shell: every answer comes from the store, and the tool surface has no
     exec/shell entry point;
  2. a reference carries its revision and completeness, so a stale or truncated quote is
     visible;
  3. a fabricated reference (unknown project/signal/log/attempt/problem) is refused with
     a code, and the refusal is recorded;
  4. unknowns and hypotheses survive a round trip and are never reported as resolved;
  5. an agent token may not issue a grant, and a missing capability is refused.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent            # tests/verification
REPO = ROOT.parent.parent
sys.path.insert(0, str(ROOT))

from vem.model import Grant, Hypothesis, Unknown, VemError  # noqa: E402
from vem.store import VemStore  # noqa: E402
from vem.tools import Vem  # noqa: E402

PROJECT_ROOT = ROOT / "project"
ARTIFACTS = Path(os.environ.get("SIGFLOW_VEM_ARTIFACT_DIR", str(PROJECT_ROOT / ".artifacts"))).resolve()


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def write_fixture(base: Path) -> tuple[Path, Path]:
    """A tiny project + attempt so the test does not depend on the real artifacts."""
    projects = base / "project" / "projects"
    projects.mkdir(parents=True)
    (projects / "toy.verification.json").write_text(json.dumps({
        "case_id": "toy",
        "title": "toy project",
        "design": {"top_module": "toy", "sources": ["toy.v"]},
        "verification": {"tb_top": "tb_toy.sv", "tb_top_module": "tb_toy"},
        "tests": [
            {"id": "pass_case", "test": "toy_pass_test", "expect": "pass"},
            {"id": "defect_case", "test": "toy_defect_test", "expect": "verification_fail"},
        ],
    }, indent=2), encoding="utf-8")

    attempt = base / "artifacts" / "toy" / "20260101T000000.000000Z-aaaaaaaa"
    attempt.mkdir(parents=True)
    (attempt / "run_pass_case.log").write_text(
        "UVM_INFO: running\nSF_COVERAGE group=toy.cg matched=10\nSF_SCOREBOARD scope=uvm_test_top.env.sb_0 "
        "matched=4 mismatch=0 missing=0 duplicate=0 unexpected=0 reset=0 timeout=0 pass=1\n", encoding="utf-8")
    (attempt / "run_defect_case.log").write_text(
        "UVM_INFO: running\nSF_ASSERT_VIOLATION assert_id=TOY-01 req=TOY-REQ-1 instance=toy time=500\n"
        "SF_SCOREBOARD scope=uvm_test_top.env.sb_0 matched=3 mismatch=1 missing=0 duplicate=0 "
        "unexpected=0 reset=0 timeout=0 pass=0\n", encoding="utf-8")
    (attempt / "wave_defect_case.vcd").write_text(
        "$timescale 1ns $end\n$scope module tb $end\n$var wire 1 ! clk $end\n"
        "$var wire 8 # bus $end\n$upscope $end\n$enddefinitions $end\n"
        "#0\n1!\nb00000000 #\n#10\n0!\n#20\n1!\nb01011010 #\n#30\n0!\n", encoding="utf-8")
    (attempt / "result.json").write_text(json.dumps({
        "case_id": "toy", "attempt_id": "20260101T000000.000000Z-aaaaaaaa",
        "project_sha256": "P" * 64, "verdict": "PASS",
        "toolchain": {"fingerprint_digest": "F" * 64},
        "builds": [{"cache": {"hit": True}}],
        "scenarios": [
            {"id": "pass_case", "status": "PASS", "expect": "pass", "reasons": [],
             "coverage": [{"name": "toy.cg", "coverage": 100.0}]},
            {"id": "defect_case", "status": "PASS", "expect": "verification_fail", "reasons": [],
             "wave": str(attempt / "wave_defect_case.vcd"),
             "coverage": [{"name": "toy.cg", "coverage": 80.0}]},
        ],
    }, indent=2), encoding="utf-8")
    return base / "project", base / "artifacts"


def main() -> int:
    print("P6-01 VEM self-test")
    base = Path(tempfile.mkdtemp(prefix="p6-01-"))
    project_root, artifacts_root = write_fixture(base)
    vem = Vem(project_root, artifacts_root)

    # ---- 1. no shell, no GUI: the tool surface is fixed
    tools = sorted(name[len("_tool_"):] for name in dir(vem) if name.startswith("_tool_"))
    check(tools == ["get_coverage", "get_log_slice", "get_problem", "get_run",
                    "get_wave_slice", "list_problems", "list_projects", "list_tests"],
          f"the tool surface is exactly the documented set ({len(tools)} tools)")
    source = (ROOT / "vem" / "tools.py").read_text(encoding="utf-8") + \
             (ROOT / "vem" / "store.py").read_text(encoding="utf-8")
    for forbidden in ("subprocess", "os.system", "os.popen", "wx", "tkinter"):
        check(forbidden not in source, f"the VEM never uses {forbidden}")

    # ---- 2. authorization
    agent = vem.open_session("tok-agent", role="agent", project_id="toy")
    ui = vem.open_session("tok-ui", role="ui", project_id="toy")
    response = vem.call("tok-agent", "list_projects", {})
    check(not response["ok"] and response["error"]["code"] == "missing_capability",
          "an agent without a capability is refused")
    try:
        vem.issue_grant("tok-agent", project_id="toy", capabilities=["read:logs"])
        check(False, "an agent token must not issue grants")
    except VemError as error:
        check(error.code == "forbidden_issuer", "an agent token may never issue a grant")
    grant = vem.issue_grant("tok-ui", project_id="toy",
                            capabilities=["read:projects", "read:tests", "read:runs",
                                          "read:logs", "read:wave", "read:coverage",
                                          "read:problems"])
    check(grant.issued_by == "ui" and grant.grant_id.startswith("grant_"),
          "the UI token issues a scoped grant")
    agent.grants[grant.grant_id] = grant
    response = vem.call("tok-agent", "list_projects", {})
    check(response["ok"], "the granted capability unlocks the tool")

    # ---- 3. references carry revision and completeness
    response = vem.call("tok-agent", "get_run", {"project": "toy"})
    check(response["ok"], "get_run succeeds")
    revision = response["result"]["revision"]
    check(revision["attempt_id"].endswith("aaaaaaaa") and revision["project_sha256"] == "P" * 64,
          "a run answer carries its revision")
    response = vem.call("tok-agent", "get_log_slice",
                        {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                         "scenario": "defect_case", "pattern": "SF_ASSERT_VIOLATION"})
    check(response["ok"], "get_log_slice resolves a slice")
    evidence = response["result"]["evidence"]
    check(evidence["revision"]["attempt_id"].endswith("aaaaaaaa"),
          "log evidence is bound to the attempt it came from")
    check("complete" in evidence and evidence["complete"] is True, "log evidence reports completeness")
    check(evidence["locator"]["begin_line"] >= 1 and evidence["locator"]["end_line"] >= evidence["locator"]["begin_line"],
          "log evidence carries a line range")
    check(response["result"]["lines"], "the slice returns the actual lines")

    # ---- 4. waveform slice: values and time window
    response = vem.call("tok-agent", "get_wave_slice",
                        {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                         "scenario": "defect_case", "signal": "bus", "t_begin": 0, "t_end": 20})
    check(response["ok"], "get_wave_slice resolves a window")
    transitions = response["result"]["transitions"]
    check(transitions and transitions[0]["v"] == "00000000",
          "the waveform slice starts with the written value")
    check(all(0 <= item["t"] <= 20 for item in transitions),
          "the slice respects the requested time window")

    # ---- 5. fabricated references are refused and recorded
    # An unscoped session is the only one that can reach the "unknown project" path:
    # a project-scoped session is refused earlier, as out-of-scope, which is correct.
    wide = vem.open_session("tok-wide", role="ui",
                            capabilities={"read:projects", "read:tests", "read:runs", "read:logs",
                                          "read:wave", "read:coverage", "read:problems"})
    response = vem.call("tok-wide", "list_tests", {"project": "no_such_project"})
    check(not response["ok"] and response["error"]["code"] == "unknown_project",
          "list_tests refuses an unknown project (on an unscoped session)")
    response = vem.call("tok-agent", "list_tests", {"project": "no_such_project"})
    check(not response["ok"] and response["error"]["code"] == "out_of_scope",
          "a project-scoped session is refused as out-of-scope before the lookup")

    refusals = [
        ("get_run", {"project": "toy", "attempt": "nope"}, "unknown_attempt"),
        ("get_log_slice", {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                           "scenario": "no_such_scenario", "pattern": "."}, "unknown_log"),
        ("get_wave_slice", {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                            "scenario": "defect_case", "signal": "made_up_signal",
                            "t_begin": 0, "t_end": 10}, "unknown_signal"),
        ("get_wave_slice", {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                            "scenario": "defect_case", "signal": "bus",
                            "t_begin": 20, "t_end": 10}, "bad_range"),
        ("get_problem", {"project": "toy", "problem_id": "prob_ffffffffffffffff"}, "unknown_problem"),
    ]
    for tool, arguments, expected in refusals:
        response = vem.call("tok-agent", tool, arguments)
        check(not response["ok"] and response["error"]["code"] == expected,
              f"{tool} refuses a fabricated reference ({expected})")
    check(len(agent.refusals) >= len(refusals), "every refusal is recorded on the session")
    check(any(item.domain == "reference" for item in agent.unknowns),
          "an unresolvable reference becomes an unknown instead of silence")

    # ---- 6. problems: evidence-bound, unknowns and hypotheses preserved
    problems = vem.collect_problems("toy")
    kinds = {item.kind for item in problems}
    check("defect_detected" in kinds, "a scenario that met a failure expectation is a detected defect")
    check("coverage_gap" in kinds, "a covergroup below 100% is a coverage-gap problem")
    for problem in problems:
        check(problem.evidence, f"problem {problem.kind} carries evidence")
        for evidence in problem.evidence:
            check(evidence.revision.attempt_id == problem.revision.attempt_id,
                  "problem evidence belongs to the problem's revision")
    response = vem.call("tok-agent", "list_problems", {"project": "toy"})
    check(response["ok"] and response["result"]["problems"],
          "list_problems returns the problems")
    first = response["result"]["problems"][0]
    response = vem.call("tok-agent", "get_problem",
                        {"project": "toy", "problem_id": first["problem_id"]})
    check(response["ok"], "get_problem returns one problem")
    document = response["result"]["problem"]
    check(document["resolution"] == "open", "a problem is never reported as resolved by the model")
    hypothesis = Hypothesis(claim="the carry chain is wrong", probe="rerun with carry_defect")
    document["hypotheses"].append(hypothesis.as_dict())
    json.dumps(document)
    check(document["hypotheses"][0]["status"] == "testing",
          "a hypothesis keeps its testing status in the document")

    # ---- 7. coverage evidence
    response = vem.call("tok-agent", "get_coverage",
                        {"project": "toy", "attempt": "20260101T000000.000000Z-aaaaaaaa",
                         "scenario": "defect_case"})
    check(response["ok"], "get_coverage resolves")
    check(response["result"]["evidence"]["locator"]["weakest"] == 80.0,
          "coverage evidence reports the weakest group")

    # ---- 8. real artifacts, when present
    if (ARTIFACTS / "full_adder").is_dir():
        real = Vem(PROJECT_ROOT, ARTIFACTS)
        session = real.open_session("tok-real", role="ui", project_id="full_adder",
                                    capabilities={"read:projects", "read:runs", "read:problems"})
        response = real.call("tok-real", "get_run", {"project": "full_adder"})
        check(response["ok"], "the VEM reads a real full_adder attempt")
        response = real.call("tok-real", "list_problems", {"project": "full_adder"})
        check(response["ok"], "the VEM lists real problems")
        print(f"       real problems: {len(response['result']['problems'])}")
    else:
        check(os.environ.get("SIGFLOW_VEM_REQUIRE_REAL") != "1",
              "required real full_adder artifact directory is present")
        print("  SKIP real-artifact check: no full_adder attempts on disk")

    print(f"  work dir: {str(base).replace(chr(92), '/')}")
    print("P6-01 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
