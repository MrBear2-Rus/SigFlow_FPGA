#!/usr/bin/env python3
"""SigFlow P5-04 -- Verification Center view model (stable API, headless-safe).

The GUI must only call a stable API, and the same view must be produced by a headless
task. This module builds that view model from the artifacts the platform already
writes, so the numbers in the UI are the numbers in the reports:

  * tests:      every project and scenario, with its expected outcome and markers
  * runs:       the latest attempt per case (verdict, cache hit, stage, artifacts)
  * coverage:   per case/test coverage from the attempt documents
  * failures:   debug links (P5-01) so a failure can jump to source/instance/wave
  * regression: the latest regression report, when one exists
  * ci:         the latest CI report, when one exists

Nothing here parses GUI state or writes to the product tree; it reads `.artifacts` and
`projects/`. A GUI panel, a CLI and a scheduled job therefore see identical data.
"""

from __future__ import annotations

import json
import re
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import debuglink  # noqa: E402

ARTIFACTS = ROOT / ".artifacts"


def _latest(pattern: str, root: Path) -> Path | None:
    candidates = sorted(root.glob(pattern))
    return candidates[-1] if candidates else None


def _read(path: Path | None) -> dict:
    if path is None or not path.is_file():
        return {}
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def collect_projects() -> list[dict]:
    projects = []
    for path in sorted((ROOT / "projects").glob("*.verification.json")):
        document = json.loads(path.read_text(encoding="utf-8"))
        tests = []
        for item in document.get("tests", []):
            tests.append({
                "test_id": item["id"],
                "uvm_test": item.get("test", ""),
                "expect": item.get("expect", "pass"),
                "mutant": item.get("mutant"),
                "markers": item.get("markers", []),
                "absent_markers": item.get("absent_markers", []),
                "error_ids": item.get("error_ids", []),
            })
        projects.append({
            "case_id": document["case_id"],
            "title": document.get("title", ""),
            "top_module": document.get("design", {}).get("top_module", ""),
            "sources": document.get("design", {}).get("sources", []),
            "tests": tests,
            "project_file": f"projects/{path.name}",
        })
    return projects


def _assertion_summary(attempt_dir: Path, test_id: str) -> dict:
    """Assertion and scoreboard counters for one scenario, read from its run log."""
    path = attempt_dir / f"run_{test_id}.log"
    summary: dict = {"total": None, "distinct": None, "failing_checks": {},
                     "scoreboard": {}}
    if not path.is_file():
        return summary
    text = path.read_text(encoding="utf-8", errors="replace")
    found = re.search(r"SF_ASSERT_SUMMARY total=(\d+) distinct=(\d+)", text)
    if found:
        summary["total"] = int(found.group(1))
        summary["distinct"] = int(found.group(2))
    for match in re.finditer(r"\b([A-Z]{2,6}-\d+)=(\d+)", text):
        name, count = match.group(1), int(match.group(2))
        if count:
            summary["failing_checks"][name] = summary["failing_checks"].get(name, 0) + count
    board = re.search(r"SF_SCOREBOARD scope=(\S+) matched=(\d+) mismatch=(\d+) missing=(\d+)",
                      text)
    if board:
        summary["scoreboard"] = {"scope": board.group(1), "matched": int(board.group(2)),
                                 "mismatch": int(board.group(3)), "missing": int(board.group(4))}
    return summary


def collect_runs() -> list[dict]:
    runs = []
    if not ARTIFACTS.exists():
        return runs
    for case_dir in sorted(item for item in ARTIFACTS.iterdir()
                           if item.is_dir() and item.name not in
                           {"build-cache", "backup", "ci", "rg", "obj", "p5", "regression"}):
        attempts = sorted(item for item in case_dir.iterdir() if item.is_dir())
        if not attempts:
            continue
        latest = attempts[-1]
        result = _read(latest / "result.json")
        if not result:
            continue
        scenarios = []
        for scenario in result.get("scenarios", []):
            coverage = {item["name"]: item.get("coverage")
                        for item in scenario.get("coverage", []) if item.get("name")}
            scenarios.append({
                "test_id": scenario.get("id", ""),
                "state": "passed" if scenario.get("status") == "PASS" else "failed",
                "reasons": scenario.get("reasons", []),
                "stage": scenario.get("stage", "none"),
                "coverage": coverage,
                "wave": scenario.get("wave"),
                # P5-04 view: the assertion/scoreboard counters a report shows
                "assertions": _assertion_summary(latest, scenario.get("id", "")),
            })
        builds = result.get("builds") or [{}]
        runs.append({
            "case_id": result.get("case_id", case_dir.name),
            "attempt_id": result.get("attempt_id", latest.name),
            "attempt_dir": str(latest.relative_to(REPO)).replace("\\", "/"),
            "verdict": result.get("verdict", ""),
            "summary": result.get("summary", ""),
            "seed": result.get("seed"),
            "cache_hit": bool((builds[0].get("cache") or {}).get("hit", False)),
            "build_stage": builds[0].get("stage", "none"),
            "scenarios": scenarios,
            "artifact_dirs": {
                "run_logs": len(list(latest.glob("run_*.log"))),
                "waves": len(list(latest.glob("*.vcd"))),
            },
        })
    return runs


def collect_failures() -> list[dict]:
    failures = []
    for run in collect_runs():
        attempt = REPO / run["attempt_dir"]
        result = _read(attempt / "result.json")
        if not result:
            continue
        links = debuglink.links_from_result(result, REPO)
        for link in links:
            failures.append({
                "case_id": run["case_id"],
                "attempt_id": run["attempt_id"],
                **link.as_dict(),
            })
    return failures


def collect_regression() -> dict:
    latest = _latest("rg/*/regression.json", ARTIFACTS)
    if latest is None:
        return {}
    document = _read(latest)
    return {
        "attempt_dir": str(latest.parent.relative_to(REPO)).replace("\\", "/"),
        "planned": document.get("planned", 0),
        "counts": document.get("counts", {}),
        "closed": document.get("closed", False),
        "duration_s": document.get("duration_s", 0),
    }


def collect_ci() -> dict:
    latest = _latest("ci/*/ci-report.json", ARTIFACTS)
    if latest is None:
        return {}
    document = _read(latest)
    return {
        "attempt_dir": str(latest.parent.relative_to(REPO)).replace("\\", "/"),
        "profile": document.get("profile", ""),
        "stages_ok": sum(1 for stage in document.get("stages", []) if stage.get("ok")),
        "stages_total": len(document.get("stages", [])),
        "execution": document.get("execution", {}),
        "timings_s": document.get("timings_s", {}),
    }


def build_view_model() -> dict:
    projects = collect_projects()
    runs = collect_runs()
    failures = collect_failures()
    by_case: dict[str, dict] = {}
    for run in runs:
        by_case[run["case_id"]] = run
    coverage = {}
    for run in runs:
        for scenario in run["scenarios"]:
            if scenario["coverage"]:
                coverage[f"{run['case_id']}/{scenario['test_id']}"] = scenario["coverage"]
    return {
        "schema": "sigflow.verification-center.v1",
        "generated_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "projects": projects,
        "runs": runs,
        "latest_by_case": {case: {"verdict": run["verdict"], "attempt_id": run["attempt_id"],
                                 "cache_hit": run["cache_hit"]}
                           for case, run in by_case.items()},
        "coverage": coverage,
        "failures": failures,
        "regression": collect_regression(),
        "ci": collect_ci(),
        "totals": {
            "projects": len(projects),
            "tests": sum(len(project["tests"]) for project in projects),
            "attempts_seen": len(runs),
            "failures": len(failures),
        },
    }


def main() -> int:
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=None,
                        help="Write the view model here (default: stdout)")
    args = parser.parse_args()
    model = build_view_model()
    text = json.dumps(model, indent=2, ensure_ascii=False) + "\n"
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8")
        print(json.dumps({"output": str(args.out).replace("\\", "/"),
                          "totals": model["totals"]}, indent=2))
    else:
        print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
