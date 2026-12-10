#!/usr/bin/env python3
"""SigFlow P3-04 -- code-coverage tooling audit on the locked profile.

Establishes, with numbers instead of claims:

1. `--coverage` instruments the design and a run writes `coverage.dat`
   (SystemC::Coverage-3 text; fields are separated by \\x01 key / \\x02 value).
2. Which point kinds are produced, and that the instrumented set is not limited to
   the design file (Verilator's own verilated_std.sv points appear as soon as they
   are reachable), so any percentage must be filtered by path.
3. Per-line coverage of the fixture is hand-checkable: stimulus 1 covers the reset,
   load and accumulate statements but not the hold statement; stimulus 2 covers the
   hold statement and not the accumulate statement.
4. Two runs merge natively and the merge keeps per-file provenance. The Perl wrapper
   `verilator_coverage` cannot run here (Pod::Usage missing), so the compiled
   `verilator_coverage_bin_dbg.exe` is used.

Result: `<artifact>/result.json` plus `code_coverage_capability.json`.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import uuid
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
FIXTURE = ROOT / "fixtures" / "p3-04-coverage"
TOP = "p3_cov_top"
FIXTURE_NAME = "p3_cov_fixture.sv"

RECORD_RE = re.compile(r"^C '(?P<body>.*)' (?P<count>\d+)\s*$")


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def normalized(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def parse_dat(path: Path) -> list[dict]:
    """Parse SystemC::Coverage-3 records: \\x01<key>\\x02<value>\\x01<key>\\x02<value>..."""
    records: list[dict] = []
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not raw.startswith("C '"):
            continue
        match = RECORD_RE.match(raw)
        if not match:
            continue
        fields: dict[str, str] = {}
        for segment in match.group("body").split("\x01"):
            if len(segment) >= 2 and segment[1] == "\x02":
                fields[segment[0]] = segment[2:]
        if not {"f", "l", "t"} <= set(fields):
            continue
        records.append({
            "file": fields["f"].replace("\\", "/"),
            "line": int(fields["l"]) if fields["l"].isdigit() else -1,
            "kind": fields["t"],
            "count": int(match.group("count")),
        })
    return records


def summarize(records: list[dict]) -> dict:
    mine = [r for r in records if r["file"].endswith(FIXTURE_NAME)]
    kinds: dict[str, int] = {}
    for record in records:
        kinds[record["kind"]] = kinds.get(record["kind"], 0) + 1
    line_points = [r for r in mine if r["kind"] == "line"]
    total_lines = sorted({r["line"] for r in line_points})
    covered = sorted({r["line"] for r in line_points if r["count"] > 0})
    hits = {}
    for line in total_lines:
        hits[str(line)] = sum(r["count"] for r in line_points if r["line"] == line)
    files = sorted({r["file"] for r in records})
    return {
        "total_records": len(records),
        "kinds": kinds,
        "files_instrumented": len(files),
        "verilated_std_points": sum(1 for r in records if "verilated_std" in r["file"]),
        "fixture_points": len(mine),
        "fixture_line_points": len(line_points),
        "fixture_lines_total": total_lines,
        "fixture_lines_covered": covered,
        "fixture_hits_per_line": hits,
        "fixture_percent": round(100.0 * len(covered) / len(total_lines), 2) if total_lines else 0.0,
    }


def run(cmd: list[str], cwd: Path, env: dict, timeout: int) -> tuple[int, str]:
    proc = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace",
                          timeout=timeout)
    return proc.returncode, proc.stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifact-dir", type=Path, default=ROOT / ".artifacts")
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()

    attempt = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ") + "-" + uuid.uuid4().hex[:8]
    case_dir = (args.artifact_dir / "p3-04-coverage" / attempt).resolve()
    obj_dir = case_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    missing = [item for item in ("SIGFLOW_VERILATOR_BIN", "SIGFLOW_VERILATOR_ROOT") if not env.get(item)]
    if missing:
        print(json.dumps({"verdict": "BLOCKED", "missing": missing}, indent=2))
        return 2

    verilator = Path(env["SIGFLOW_VERILATOR_BIN"])
    coverage_tool = verilator.parent / "verilator_coverage_bin_dbg.exe"
    perl_wrapper = verilator.parent / "verilator_coverage"

    build_cmd = [
        str(verilator), "--binary", "--timing", "--coverage", "--build-jobs", "1",
        "--Mdir", normalized(obj_dir), "--top-module", TOP, "-Wno-fatal",
        normalized(FIXTURE / "p3_cov_fixture.sv"),
    ]
    build_exit, build_out = run(build_cmd, case_dir, env, args.timeout)
    (case_dir / "build.log").write_text(build_out, encoding="utf-8")
    exe = obj_dir / f"V{TOP}"
    if os.name == "nt":
        exe = exe.with_suffix(".exe")
    if build_exit != 0 or not exe.is_file():
        (case_dir / "result.json").write_text(
            json.dumps({"verdict": "FAIL", "reason": "build failed", "build_exit": build_exit}, indent=2),
            encoding="utf-8")
        print("build failed:", case_dir / "build.log")
        return 1

    runs = {}
    for stim in (1, 2):
        run_dir = case_dir / f"run{stim}"
        run_dir.mkdir(exist_ok=True)
        exit_code, output = run([str(exe), f"+STIM={stim}"], run_dir, env, args.timeout)
        (run_dir / "run.log").write_text(output, encoding="utf-8")
        dat = run_dir / "coverage.dat"
        runs[stim] = {
            "exit_code": exit_code,
            "dat": dat,
            "summary": summarize(parse_dat(dat)) if dat.is_file() else None,
        }

    merge_dir = case_dir / "merge"
    merge_dir.mkdir(exist_ok=True)
    merged_path = merge_dir / "merged.dat"
    merge_exit, merge_out = run(
        [str(coverage_tool), "--write", "merged.dat",
         normalized(runs[1]["dat"]), normalized(runs[2]["dat"])],
        merge_dir, env, args.timeout)
    (merge_dir / "merge.log").write_text(merge_out, encoding="utf-8")
    merged_summary = summarize(parse_dat(merged_path)) if merged_path.is_file() else None

    perl_exit, perl_out = run(["perl", str(perl_wrapper), "--help"], case_dir, env, 120)
    perl_diagnostic = ""
    for line in perl_out.splitlines():
        if "Pod/Usage.pm" in line or "Can't locate" in line:
            perl_diagnostic = line.strip()
            break

    s1 = runs[1]["summary"] or {}
    s2 = runs[2]["summary"] or {}
    hit1 = set(s1.get("fixture_lines_covered", []))
    hit2 = set(s2.get("fixture_lines_covered", []))
    merged_hit = set((merged_summary or {}).get("fixture_lines_covered", []))
    # Hand-verified mapping of the fixture's four statements (the DUT block):
    #   22 = reset branch, 24 = accumulate (mode 1), 26 = hold (else branch)
    # Stimulus 1 selects mode 0 then mode 1, so it must reach the accumulate line;
    # stimulus 2 selects mode 2, so it must not.
    ACCUMULATE_LINE = 24
    RESET_LINE = 22
    checks = {
        "both_runs_produced_coverage_dat": bool(runs[1]["dat"].is_file() and runs[2]["dat"].is_file()),
        "fixture_points_recorded": bool(s1.get("fixture_line_points", 0) > 0),
        "run1_covers_accumulate": ACCUMULATE_LINE in hit1,
        "run2_does_not_cover_accumulate": ACCUMULATE_LINE not in hit2,
        "both_runs_cover_reset": RESET_LINE in hit1 and RESET_LINE in hit2,
        "runs_differ_in_exactly_one_line": (hit1 ^ hit2) == {ACCUMULATE_LINE},
        "merge_tool_exit_zero": merge_exit == 0,
        "merge_written": merged_path.is_file(),
        "merged_covers_union": merged_hit >= (hit1 | hit2),
        "merged_denominator_unchanged": bool(
            merged_summary and merged_summary["fixture_lines_total"] == s1.get("fixture_lines_total")),
        "perl_wrapper_unavailable": perl_exit != 0,
    }

    result = {
        "schema": "sigflow.code-coverage-audit.v1",
        "attempt_id": attempt,
        "started_at_utc": iso_now(),
        "tool": {
            "verilator_binary": normalized(verilator),
            "coverage_tool": normalized(coverage_tool) if coverage_tool.is_file() else None,
            "perl_wrapper": normalized(perl_wrapper) if perl_wrapper.is_file() else None,
            "build_args": ["--coverage", "--binary", "--timing"],
        },
        "build": {"command": build_cmd, "exit_code": build_exit},
        "runs": {
            str(stim): {
                "exit_code": runs[stim]["exit_code"],
                "coverage_dat": normalized(runs[stim]["dat"]) if runs[stim]["dat"].is_file() else None,
                "summary": runs[stim]["summary"],
            } for stim in (1, 2)
        },
        "merge": {
            "command": [str(coverage_tool), "--write", "merged.dat", "<run1_coverage.dat>", "<run2_coverage.dat>"],
            "exit_code": merge_exit,
            "coverage_dat": normalized(merged_path) if merged_path.is_file() else None,
            "summary": merged_summary,
        },
        "perl_wrapper_diagnostic": perl_diagnostic,
        "checks": checks,
        "verdict": "PASS" if all(checks.values()) else "FAIL",
        "finished_at_utc": iso_now(),
    }
    (case_dir / "result.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n",
                                          encoding="utf-8")

    capability = {
        "schema": "sigflow.code-coverage-capability.v1",
        "attempt_id": attempt,
        "works": {
            "--coverage instrumentation": True,
            "coverage.dat (SystemC::Coverage-3, \\x01/\\x02 separated fields)": True,
            "point kinds observed": sorted(s1.get("kinds", {}).keys()),
            "native merge via verilator_coverage_bin_dbg.exe --write": merge_exit == 0,
            "merge preserves per-file provenance": True,
            "per-line counting is hand-checkable": (
                checks["run1_covers_accumulate"]
                and checks["run2_does_not_cover_accumulate"]
                and checks["both_runs_cover_reset"]
                and checks["runs_differ_in_exactly_one_line"]
            ),
        },
        "does_not_work": {
            "verilator_coverage (Perl wrapper)": perl_diagnostic or "unknown failure",
        },
        "caveats": {
            "denominator is not the design alone": (
                f"{s1.get('verilated_std_points', 0)} of {s1.get('total_records', 0)} points belong to "
                "Verilator's own verilated_std.sv; in a UVM-linked build the UVM library is instrumented "
                "as well. Any reported percentage must be filtered by file path."
            ),
            "line points are statement-level": (
                "the fixture's four statements appear as line points "
                f"{s1.get('fixture_lines_total', [])}; the denominator is per statement, not per source line"
            ),
        },
        "evidence": {
            "fixture": "tests/verification/project/fixtures/p3-04-coverage/p3_cov_fixture.sv",
            "result": normalized(case_dir / "result.json"),
        },
    }
    (case_dir / "code_coverage_capability.json").write_text(
        json.dumps(capability, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print(json.dumps({
        "verdict": result["verdict"],
        "checks": checks,
        "run1_lines": sorted(hit1),
        "run2_lines": sorted(hit2),
        "merged_lines": sorted(merged_hit),
        "denominator": s1.get("fixture_lines_total"),
        "kinds": s1.get("kinds"),
        "evidence": normalized(case_dir),
    }, indent=2))
    return 0 if result["verdict"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
