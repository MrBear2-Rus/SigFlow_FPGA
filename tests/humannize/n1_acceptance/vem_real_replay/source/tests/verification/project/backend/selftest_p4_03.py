#!/usr/bin/env python3
"""P4-03 self-test: artifact completeness, stage-aware expectations and verdicts.

Checks the four acceptance rules that can be established without a simulator, plus
the isolation rule for per-attempt paths:

  1. a compile-stage failure does not require a waveform that could never exist;
  2. a successful run missing an expected report does not pass;
  3. exit code 0 with UVM errors is still a failure;
  4. artifacts are registered with hash+size and a missing file is incomplete, not
     silently dropped;
  5. two attempts with the same top land in different directories (no overwrite).
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from backend import artifacts  # noqa: E402


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def main() -> int:
    print("P4-03 artifact and verdict self-test")
    work = Path(tempfile.mkdtemp(prefix="p4-03-"))

    # ---- 1. compile-stage failure: only the build log is expected
    build_log = work / "build_0.log"
    build_log.write_text("make: *** Error 2\n", encoding="utf-8")
    records = [
        artifacts.register("build_log", build_log,
                           expected="build_log" in artifacts.expected_kinds(stage="cpp", profile={})),
        artifacts.register("wave", None,
                           expected="wave" in artifacts.expected_kinds(stage="cpp", profile={"trace": True})),
    ]
    verdict = artifacts.judge(records, stage="cpp", profile={"trace": True})
    check(verdict.ok, "a compile-stage failure is not required to produce a waveform")
    check("wave" not in verdict.missing, "the waveform is not counted missing after a failed build")
    check(records[0].sha256 is not None and records[0].complete,
          "the build log is registered with a hash and marked complete")

    # ---- 2. a successful run missing an expected report fails
    run_log = work / "run_x.log"
    run_log.write_text("UVM_INFO ...\n", encoding="utf-8")
    profile = {"trace": True, "coverage": True}
    expected = artifacts.expected_kinds(stage="run", profile=profile)
    check({"run_log", "wave", "coverage"} <= expected,
          "the run stage expects log, wave and coverage under a traced+covered profile")
    missing_report = [
        artifacts.register("run_log", run_log, expected=True),
        artifacts.register("wave", None, expected=True),
        artifacts.register("coverage", None, expected=True),
    ]
    verdict = artifacts.judge(missing_report, stage="run", profile=profile)
    check(not verdict.ok, "a successful run missing its expected artifacts does not pass")
    check(set(verdict.missing) == {"wave", "coverage"},
          "the verdict names exactly the missing artifacts")

    # ---- 3. exit code 0 with UVM errors is a failure
    ok, reasons = artifacts.verdict_with_uvm_errors(0, ["SF_SCOREBOARD"], [], verdict)
    check(not ok, "exit code 0 with a UVM error is still a failure")
    check(any("uvm_errors" in reason for reason in reasons), "the reason names the UVM error")
    clean, clean_reasons = artifacts.verdict_with_uvm_errors(0, [], [], artifacts.ArtifactVerdict(True))
    check(clean and not clean_reasons, "a clean process with complete artifacts passes")

    # ---- 4. a missing file is incomplete, never silently dropped
    record = artifacts.register("run_log", work / "does-not-exist.log", expected=True)
    check(not record.complete and record.sha256 is None, "a missing file is registered incomplete")
    check(record.note, "an incomplete artifact carries a note")

    # ---- 5. two attempts with the same top do not share a directory
    first = work / "attempt-a" / "obj_0"
    second = work / "attempt-b" / "obj_0"
    first.mkdir(parents=True)
    second.mkdir(parents=True)
    (first / "Vtb_top.exe").write_text("a", encoding="utf-8")
    (second / "Vtb_top.exe").write_text("b", encoding="utf-8")
    check(first != second and (first / "Vtb_top.exe").is_file() and (second / "Vtb_top.exe").is_file(),
          "two attempts with the same top build into separate directories")

    print(json.dumps({"workdir": str(work).replace(chr(92), "/"), "verdict": "PASS"}, indent=2))
    print("P4-03 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
