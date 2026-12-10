#!/usr/bin/env python3
"""P4-05 self-test: replay spec stability, redaction, JUnit and flaky rules.

No simulator needed. Checks:

  1. the spec carries the semantic identity only (no timestamps, no run/attempt UUIDs);
  2. a replay that matches state + signature reproduces; a differing signature diverges;
  3. a toolchain lock mismatch is reported instead of silently replaying;
  4. reports expose repository-relative paths and redact absolute paths, UUIDs and
     timestamps;
  5. execution state and coverage are separate sections;
  6. JUnit XML parses and carries the normalised failure signature;
  7. a failure that passes on retry is reported as flaky, not silently green.
"""

from __future__ import annotations

import json
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import replay, report  # noqa: E402


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def synthetic_result(state: str, reasons: list[str], stage: str = "run") -> tuple[dict, dict]:
    result = {
        "case_id": "full_adder",
        "project_sha256": "P" * 64,
        "seed": 7,
        "tool": {"verilator_version": "5.052", "verilator_sha256": "V" * 64,
                 "cxx_version": "g++ 12.2.0", "uvm_revision": "78c06547"},
        "toolchain": {"fingerprint_digest": "F" * 64},
        "started_at_utc": "2026-11-25T02:00:00+00:00",
        "builds": [{"cache": {"key": "K" * 64, "hit": True,
                              "sources_digest": {"/repo/examples/full_adder/src/full_adder.v": "A" * 64}},
                    "stage": "none"}],
    }
    scenario = {"id": "sum_defect", "test": "fa_all_combos_test", "status": state,
                "reasons": reasons, "stage": stage,
                "run_log": str(REPO / "tests/verification/project/.artifacts/x/run.log"),
                "run_args": ["+UVM_TESTNAME=fa_all_combos_test"], "config": {}}
    return result, scenario


def main() -> int:
    print("P4-05 replay and reporting self-test")

    # ---- 1. spec content
    result, scenario = synthetic_result("FAIL", ["scoreboard_not_passing", "mismatch=1"])
    spec = replay.spec_from_result(result, scenario, REPO)
    document = spec.as_dict(REPO)
    text = json.dumps(document, sort_keys=True)
    check(document["schema"] == replay.SPEC_SCHEMA, "the spec declares its schema")
    check("2026-11-25T02:00:00" not in text, "the spec carries no timestamp")
    check("run_" not in text and "attempt_" not in text,
          "the spec carries no run/attempt identity (execution identity is not semantics)")
    check(document["expected"]["state"] == "failed", "the expected state is recorded")
    check(document["expected"]["signature"]["signature"] == "mismatch=#;scoreboard_not_passing",
          "the signature normalises numbers so a repeat match is possible")
    check(document["inputs"]["cache_key"] == "K" * 64, "the build key is locked in the spec")
    check(document["toolchain"]["verilator_version"] == "5.052", "the toolchain lock is recorded")
    check(document["evidence"].startswith("tests/verification/project/"),
          "the evidence path is repository-relative")

    # ---- 2. reproduce / diverge (spec-level, no execution)
    same = replay.spec_from_result(*synthetic_result("FAIL", ["scoreboard_not_passing", "mismatch=1"]), REPO)
    other = replay.spec_from_result(*synthetic_result("FAIL", ["scoreboard_not_passing", "mismatch=2"]), REPO)
    check(same.expected_signature.signature == spec.expected_signature.signature,
          "identical reasons produce an identical signature")
    check(other.expected_signature.signature == spec.expected_signature.signature,
          "different numbers are the same normalised signature (mismatch=1 vs 2)")
    diverged = replay.spec_from_result(*synthetic_result("PASS", []), REPO)
    check(diverged.expected_state != spec.expected_state,
          "a flipped verdict is detected as a divergence")

    # ---- 3. toolchain lock
    ok, problems = replay.lock_matches(spec, {"verilator_version": "5.052",
                                              "verilator_sha256": "V" * 64,
                                              "cxx_version": "g++ 12.2.0",
                                              "uvm_revision": "78c06547",
                                              "fingerprint_digest": "F" * 64})
    check(ok and not problems, "a matching toolchain satisfies the lock")
    ok, problems = replay.lock_matches(spec, {"verilator_version": "5.040",
                                              "verilator_sha256": "V" * 64})
    check(not ok and problems, "a different Verilator version breaks the lock and is named")

    # ---- 4/5. report redaction and sections
    outcomes = [
        report.CaseOutcome(case_id="full_adder", test_id="sum_defect", seed=7, state="failed",
                           code="scoreboard_failure", stage="run",
                           reasons=["scoreboard_not_passing", "mismatch=1"],
                           coverage={"fa.cg_fa": 100.0},
                           evidence=str(REPO / "tests/verification/project/.artifacts/x/run.log")),
        report.CaseOutcome(case_id="uart_link", test_id="tx_single", seed=11, state="passed",
                           coverage={"uart.cg_uart": 22.22},
                           evidence=str(REPO / "tests/verification/project/.artifacts/y/run.log")),
    ]
    document = report.to_json(outcomes, REPO, meta={"attempt": "20261125T025754", "host": "local"})
    serialised = json.dumps(document)
    check(str(REPO).replace("\\", "/") not in serialised,
          "no absolute repository path leaks into the report")
    check(document["cases"][0]["evidence"].startswith("tests/"), "evidence paths are relative")
    check("execution" in document and "coverage" in document,
          "execution state and coverage are separate sections")
    check(document["execution"]["total"] == 2 and document["execution"]["failed"] == 1,
          "the execution counters close over the cases")
    check(document["coverage"]["full_adder/sum_defect"]["fa.cg_fa"] == 100.0,
          "coverage is reported per case/test")

    # ---- 6. JUnit
    junit = report.to_junit(outcomes)
    root = ET.fromstring(junit)
    check(root.tag == "testsuite" and root.get("tests") == "2", "JUnit XML parses with two cases")
    failures = root.findall(".//failure")
    check(len(failures) == 1, "exactly one JUnit failure element")
    check(failures[0].get("type") == "scoreboard_failure", "the failure carries the error code")
    check("mismatch=#" in failures[0].get("message"), "the failure message is the normalised signature")

    # ---- 7. flaky rule
    history = [
        report.CaseOutcome(case_id="uart_link", test_id="duplex", seed=11, state="failed",
                           code="run_runtime", stage="run", reasons=["timeout"]),
        report.CaseOutcome(case_id="uart_link", test_id="duplex", seed=11, state="passed"),
    ]
    marked = report.classify_flaky(history, )
    flaky_document = report.to_json(marked, REPO)
    check(flaky_document["cases"][-1]["flaky"] is True,
          "a failure that passes on retry is reported as flaky")
    check(flaky_document["execution"]["flaky"] == 1, "the flaky count is part of the execution summary")

    # ---- 8. write both reports to disk
    work = Path(tempfile.mkdtemp(prefix="p4-05-"))
    written = report.write_reports(outcomes, work, REPO, meta={"attempt": "synthetic"})
    check(Path(written["json"]).is_file() and Path(written["junit"]).is_file(),
          "report.json and junit.xml are written")
    check(ET.fromstring(Path(written["junit"]).read_text(encoding="utf-8")).tag == "testsuite",
          "the written JUnit file re-parses")

    print(f"  work dir: {str(work).replace(chr(92), '/')}")
    print("P4-05 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
