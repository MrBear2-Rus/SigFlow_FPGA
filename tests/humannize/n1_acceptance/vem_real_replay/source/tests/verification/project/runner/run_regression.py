#!/usr/bin/env python3
"""SigFlow P4-04 -- regression entry point.

Fans a test x seed x config matrix out over the existing project runner, one cell per
job, with budgets, cancellation and closed state accounting. Each cell invokes
`run_project.py` (the single execution pipeline) into its own artifact directory, so
cells cannot overwrite each other's logs, waveforms or results.

Usage:
  python tests/verification/project/runner/run_regression.py \
      --project full_adder --test all_combos --seeds 7,101 \
      --cxx-flags "-O1 -Wa,-mbig-obj"
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent      # tests/verification/project
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import model  # noqa: E402
from backend.regression import Budget, RegressionRunner, build_matrix  # noqa: E402
from backend.supervisor import Supervisor  # noqa: E402


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", action="append", required=True,
                        help="Project case id; repeat to include several projects")
    parser.add_argument("--test", action="append", default=None,
                        help="Scenario id; default: every scenario of the selected projects")
    parser.add_argument("--seeds", default="1", help="Comma-separated seeds, e.g. 7,101")
    parser.add_argument("--config", action="append", default=[],
                        help="k=v pairs added to every cell (repeatable)")
    parser.add_argument("--artifact-dir", type=Path, default=ROOT / ".artifacts")
    parser.add_argument("--wall-clock", type=int, default=7200)
    parser.add_argument("--per-job", type=int, default=1800)
    parser.add_argument("--cxx-flags", default="", help="Passed through to the project runner")
    parser.add_argument("--no-cache", action="store_true", help="Passed through to the project runner")
    parser.add_argument("--cancel-flag", type=Path, default=None,
                        help="Create this file to cancel the remaining cells")
    args = parser.parse_args()

    seeds = [int(item) for item in args.seeds.split(",") if item.strip()]
    configs = []
    if args.config:
        config = {}
        for item in args.config:
            key, _, value = item.partition("=")
            config[key.strip()] = value.strip()
        configs.append(config)

    projects = {}
    for path in sorted((ROOT / "projects").glob("*.verification.json")):
        document = json.loads(path.read_text(encoding="utf-8"))
        projects[document["case_id"]] = document

    unknown = [item for item in args.project if item not in projects]
    if unknown:
        parser.error(f"unknown project id(s): {', '.join(unknown)}")

    tests: list[str] = []
    for case_id in args.project:
        wanted = args.test or [item["id"] for item in projects[case_id]["tests"]]
        for test_id in wanted:
            if test_id not in {item["id"] for item in projects[case_id]["tests"]}:
                parser.error(f"unknown test id {test_id!r} in project {case_id}")
            tests.append(f"{case_id}:{test_id}")

    cells, duplicates = build_matrix(tests, seeds, configs)
    budget = Budget(wall_clock_s=args.wall_clock, per_job_s=args.per_job, max_parallel=1)

    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S")
    attempt_dir = (args.artifact_dir / "rg" / stamp).resolve()
    attempt_dir.mkdir(parents=True, exist_ok=True)

    runner_py = ROOT / "runner" / "run_project.py"

    def command_for(cell, workdir: Path) -> list[str]:
        project_id, _, test_id = cell.test_id.partition(":")
        command = [
            sys.executable, str(runner_py),
            "--project", project_id,
            "--test", test_id,
            "--seed", str(cell.seed),
            "--artifact-dir", str(workdir),
            # Object directories go to a short shared root: the evidence tree under
            # .artifacts/rg/<stamp>/jNN is already deep, and generated UVM file names
            # push the object path past the Windows limit otherwise.
            "--object-root", str(ROOT / ".artifacts" / "obj"),
            "--prune-objects",
        ]
        if args.cxx_flags:
            command.extend(["--cxx-flags", args.cxx_flags])
        if args.no_cache:
            command.append("--no-cache")
        # Per-cell config overrides are passed through as run-time plusargs by name;
        # the project runner owns the merge, so the regression never re-implements it.
        for name, value in sorted(cell.config):
            command.extend(["--config", f"{name}={value}"])
        return command

    regression = RegressionRunner(artifacts_root=attempt_dir, env=dict(os.environ),
                                  supervisor=Supervisor(kill_grace_s=5.0))
    report = regression.execute(
        cells, budget, command_for=command_for,
        new_run_id=model.new_run_id, new_attempt_id=model.new_attempt_id,
        cancel_flag=args.cancel_flag,
    )
    document = report.as_dict()
    document["duplicates_removed"] = duplicates
    document["started_at_utc"] = iso_now()
    document["attempt_dir"] = str(attempt_dir).replace("\\", "/")
    document["project"] = args.project
    document["seeds"] = seeds

    out = attempt_dir / "regression.json"
    out.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print(json.dumps({"planned": document["planned"], "counts": document["counts"],
                      "closed": document["closed"], "duplicates_removed": duplicates,
                      "report": str(out).replace("\\", "/")}, indent=2))
    return 0 if document["closed"] and document["counts"].get("failed", 0) == 0 \
        and document["counts"].get("error", 0) == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
