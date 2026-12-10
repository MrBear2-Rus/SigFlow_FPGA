#!/usr/bin/env python3
"""SigFlow P4-06 -- CI entry point for the verification platform.

One command runs the platform baseline and writes machine-readable reports:

  stage 1  toolchain lock          (P4-01)  -- fingerprint + version evidence
  stage 2  contract self-tests     (P4-02/03/04/05) -- identity, artifacts, regression, replay
  stage 3  capability fixtures      (P3-01 SVA matrix, P3-04 coverage audit)
  stage 4  instance smoke           (one positive scenario per design class)
  stage 5  instance defects         (one preset defect per design class)
  stage 6  report                   (P4-05)  -- report.json + junit.xml

Profiles:
  smoke  (default) runs stage 1..6 with the cheapest evidence: cached builds only for
         stage 4/5, so a fresh checkout reuses whatever the cache holds and never
         rebuilds a UVM model unless it must.
  full   adds every scenario of both projects plus the regression and replay checks.

Exit code is 0 only when every required stage passes. A missing environment is a
`blocked` result, not a failure, and is reported as such.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import report  # noqa: E402
from backend.toolchain import Toolchain, ToolchainError  # noqa: E402


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def run(command: list[str], *, cwd: Path, timeout: int) -> tuple[int, str, float]:
    started = time.time()
    try:
        proc = subprocess.run(command, cwd=str(cwd), stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace",
                              timeout=timeout)
        return proc.returncode, proc.stdout, time.time() - started
    except subprocess.TimeoutExpired as exc:
        return None, f"timeout after {timeout}s\n{(exc.stdout or '')}", time.time() - started


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", choices=["smoke", "full"], default="smoke")
    parser.add_argument("--cxx-flags", default="-O1 -Wa,-mbig-obj",
                        help="Generated-model C++ flags; the default keeps the UVM build "
                             "inside this machine's memory and object limits")
    parser.add_argument("--out", type=Path, default=ROOT / ".artifacts" / "ci")
    parser.add_argument("--timeout", type=int, default=5400)
    args = parser.parse_args()

    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S")
    out_dir = (args.out / f"{stamp}-{args.profile}").resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    python = sys.executable
    outcomes: list[report.CaseOutcome] = []
    stages: list[dict] = []
    timings: dict[str, float] = {}

    def record(stage: str, case_id: str, test_id: str, state: str,
               code: str = "", reasons: list[str] | None = None,
               stage_name: str = "none", evidence: str | None = None,
               coverage: dict | None = None, duration: float | None = None) -> None:
        outcomes.append(report.CaseOutcome(
            case_id=case_id, test_id=test_id, seed=None, state=state, code=code,
            stage=stage_name, reasons=list(reasons or []), coverage=coverage or {},
            evidence=evidence))
        if duration is not None:
            timings.setdefault(case_id, 0.0)
            timings[case_id] += duration

    def run_script(script: Path, *arguments: str, timeout: int | None = None) -> tuple[int, str, float]:
        command = [python, str(script), *arguments]
        return run(command, cwd=REPO, timeout=timeout or args.timeout)

    # ---------------------------------------------------------------- stage 1
    print("[1/6] toolchain lock")
    try:
        toolchain = Toolchain.discover()
        lock_ok = True
        lock_reason = f"verilator {toolchain.verilator.version}, cxx {toolchain.cxx.version}, uvm {toolchain.uvm.version}"
    except ToolchainError as exc:
        toolchain = None
        lock_ok = False
        lock_reason = str(exc)
    stages.append({"stage": "toolchain", "ok": lock_ok, "detail": lock_reason})
    record("toolchain", "platform", "toolchain-lock",
           "passed" if lock_ok else "blocked",
           code="" if lock_ok else "toolchain_missing",
           reasons=[] if lock_ok else [lock_reason])
    if not lock_ok:
        _finish(out_dir, outcomes, stages, timings, args, toolchain=None)
        return 2

    # ---------------------------------------------------------------- stage 2
    print("[2/6] contract self-tests")
    for name in ("selftest_p4_02.py", "selftest_p4_03.py", "selftest_p4_04.py", "selftest_p4_05.py"):
        script = ROOT / "backend" / name
        code, output, duration = run_script(script, timeout=max(600, args.timeout // 4))
        (out_dir / f"{name}.log").write_text(output, encoding="utf-8")
        ok = code == 0 and "PASS" in output
        stages.append({"stage": name, "ok": ok, "duration_s": round(duration, 1)})
        record("contract", "platform", name.replace("selftest_", "").replace(".py", ""),
               "passed" if ok else "failed",
               code="" if ok else "domain_rejected",
               reasons=[] if ok else [f"exit={code}"],
               evidence=str(out_dir / f"{name}.log"), duration=duration)

    # ---------------------------------------------------------------- stage 3
    print("[3/6] capability fixtures")
    fixture_tests = [("p3-01-sva", ROOT / "runner" / "run_fixture.py")]
    for fixture_id, script in fixture_tests:
        code, output, duration = run_script(script, "--fixture", fixture_id, "--prune-objects")
        (out_dir / f"fixture-{fixture_id}.log").write_text(output, encoding="utf-8")
        ok = code == 0
        stages.append({"stage": f"fixture:{fixture_id}", "ok": ok, "duration_s": round(duration, 1)})
        record("fixture", "platform", fixture_id, "passed" if ok else "failed",
               code="" if ok else "build_syntax",
               reasons=[] if ok else [f"exit={code}"],
               evidence=str(out_dir / f"fixture-{fixture_id}.log"), duration=duration)

    code, output, duration = run_script(ROOT / "runner" / "audit_coverage.py", "--timeout", "900")
    (out_dir / "coverage-audit.log").write_text(output, encoding="utf-8")
    ok = code == 0
    stages.append({"stage": "coverage-audit", "ok": ok, "duration_s": round(duration, 1)})
    record("fixture", "platform", "p3-04-coverage", "passed" if ok else "failed",
           code="" if ok else "build_cpp", reasons=[] if ok else [f"exit={code}"],
           evidence=str(out_dir / "coverage-audit.log"), duration=duration)

    # ---------------------------------------------------------------- stage 3b
    # P5 mechanisms (waveform formats/benchmark, session capabilities, Verification
    # Center panel) are checks, not manual steps: they run here so a regression in any
    # of them fails the baseline.
    print("[3b/6] P5 mechanism checks")
    p5_script = ROOT.parent / "p5" / "run_p5_checks.py"
    p5_json = out_dir / "p5-checks.json"
    code, output, duration = run_script(p5_script, "--out", str(p5_json), timeout=1800)
    (out_dir / "p5-checks.log").write_text(output, encoding="utf-8")
    p5_document = {}
    if p5_json.is_file():
        try:
            p5_document = json.loads(p5_json.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            p5_document = {}
    p5_checks = p5_document.get("checks", [])
    if not p5_checks:
        stages.append({"stage": "p5-checks", "ok": False, "duration_s": round(duration, 1)})
        record("mechanism", "platform", "p5-checks", "failed",
               code="domain_rejected", reasons=[f"exit={code}"],
               evidence=str(out_dir / "p5-checks.log"), duration=duration)
    for check in p5_checks:
        ok_check = check.get("state") == "passed"
        stages.append({"stage": f"p5:{check.get('check')}", "ok": ok_check,
                       "duration_s": check.get("duration_s")})
        record("mechanism", "platform", check.get("check", "unknown"),
               "passed" if ok_check else "failed",
               code="" if ok_check else "domain_rejected",
               reasons=list(check.get("capabilities", [])) if not ok_check else [],
               evidence=str(out_dir / "p5-checks.log"),
               duration=check.get("duration_s"))

    # ---------------------------------------------------------------- stage 3c
    # P6 mechanisms: the VEM tool surface, the failure analyzer, the proposal loop and
    # the audit chain. They are cheap except the loop, which spends one cached run.
    print("[3c/6] P6 agent checks")
    for name in ("selftest_p6_01.py", "selftest_p6_02.py", "selftest_p6_03.py",
                 "selftest_p6_04.py"):
        script = ROOT.parent / "vem" / name
        if not script.is_file():
            continue
        code, output, duration = run_script(script, timeout=max(1800, args.timeout // 3))
        (out_dir / f"{name}.log").write_text(output, encoding="utf-8")
        ok_agent = code == 0 and "PASS" in output
        stages.append({"stage": f"p6:{name}", "ok": ok_agent, "duration_s": round(duration, 1)})
        record("agent", "platform", name.replace("selftest_", "").replace(".py", ""),
               "passed" if ok_agent else "failed",
               code="" if ok_agent else "domain_rejected",
               reasons=[] if ok_agent else [f"exit={code}"],
               evidence=str(out_dir / f"{name}.log"), duration=duration)

    # ---------------------------------------------------------------- stage 4/5
    print("[4/6] instance smoke; [5/6] instance defects")
    # Selection is derived from the project documents, never from a hard-coded list of
    # instance names: the platform baseline must still run with any one instance
    # removed, and a new instance is picked up by dropping its project file in.
    selection: dict[str, list[str]] = {}
    for path in sorted((ROOT / "projects").glob("*.verification.json")):
        document = json.loads(path.read_text(encoding="utf-8"))
        case_id = document["case_id"]
        tests = document.get("tests", [])
        if args.profile == "full":
            selection[case_id] = [item["id"] for item in tests]
            continue
        chosen: list[str] = []
        positive = next((item["id"] for item in tests
                         if item.get("expect", "pass") == "pass"
                         and not item["id"].startswith("inject_")), None)
        clean = next((item["id"] for item in tests if "clean" in item["id"]), None)
        negative = next((item["id"] for item in tests
                         if item.get("expect", "pass") != "pass"), None)
        for candidate in (positive, clean, negative):
            if candidate and candidate not in chosen:
                chosen.append(candidate)
        selection[case_id] = chosen[:3]

    for case_id, tests in selection.items():
        for test_id in tests:
            command = [python, str(ROOT / "runner" / "run_project.py"),
                       "--project", case_id, "--test", test_id, "--seed", "7",
                       "--prune-objects", "--artifact-dir", str(out_dir / "projects"),
                       "--object-root", str(ROOT / ".artifacts" / "obj"),
                       "--cxx-flags", args.cxx_flags]
            code, output, duration = run(command, cwd=REPO, timeout=args.timeout)
            log_path = out_dir / f"project-{case_id}-{test_id}.log"
            log_path.write_text(output, encoding="utf-8")
            ok = code == 0
            stages.append({"stage": f"project:{case_id}/{test_id}", "ok": ok,
                           "duration_s": round(duration, 1)})
            # Coverage is read back from the attempt document when present, so the
            # report keeps execution state and coverage separate.
            coverage = {}
            for result_file in sorted((out_dir / "projects").rglob("result.json")):
                try:
                    document = json.loads(result_file.read_text(encoding="utf-8"))
                except (OSError, ValueError):
                    continue
                if document.get("case_id") != case_id:
                    continue
                for scenario in document.get("scenarios", []):
                    if scenario.get("id") == test_id:
                        coverage = {item["name"]: item["coverage"]
                                    for item in scenario.get("coverage", [])}
            record("project", case_id, test_id, "passed" if ok else "failed",
                   code="" if ok else "run_runtime",
                   reasons=[] if ok else [f"exit={code}"],
                   evidence=str(log_path), coverage=coverage, duration=duration)

    return _finish(out_dir, outcomes, stages, timings, args, toolchain=toolchain)


def _finish(out_dir: Path, outcomes, stages, timings, args, *, toolchain) -> int:
    print("[6/6] report")
    document = {
        "schema": "sigflow.ci-report.v1",
        "profile": args.profile,
        "cxx_flags": args.cxx_flags,
        "generated_at_utc": iso_now(),
        "toolchain": toolchain.as_dict() if toolchain else None,
        "stages": stages,
        "timings_s": {key: round(value, 1) for key, value in sorted(timings.items())},
    }
    written = report.write_reports(outcomes, out_dir, REPO, meta={
        "profile": args.profile, "generated_at": document["generated_at_utc"],
    })
    document["report_json"] = written["json"]
    document["report_junit"] = written["junit"]
    document["execution"] = written["document"]["execution"]
    document["blocked"] = any(stage.get("state") == "blocked" for stage in stages)
    report_path = out_dir / "ci-report.json"
    report_path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n",
                           encoding="utf-8")
    failed = [item for item in outcomes if item.state not in ("passed",)]
    print(json.dumps({
        "profile": args.profile,
        "stages_ok": sum(1 for stage in stages if stage.get("ok")),
        "stages_total": len(stages),
        "execution": written["document"]["execution"],
        "timings_s": document["timings_s"],
        "report": str(report_path).replace("\\", "/"),
        "junit": written["junit"],
        "failed_cases": [f"{item.case_id}/{item.test_id}" for item in failed],
    }, indent=2))
    blocked = any(item.state == "blocked" for item in outcomes)
    return 2 if blocked else (0 if not failed else 1)


if __name__ == "__main__":
    raise SystemExit(main())
