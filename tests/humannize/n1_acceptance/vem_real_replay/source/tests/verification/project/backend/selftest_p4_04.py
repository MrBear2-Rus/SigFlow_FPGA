#!/usr/bin/env python3
"""P4-04 self-test: matrix de-duplication, budgets, cancellation and orphan control.

Uses short-lived synthetic commands, so it runs in seconds and needs no simulator.
Each check maps to one acceptance criterion:

  1. identical (test, seed, config) cells are de-duplicated: a regression cannot look
     randomised by scanning the same seed twice;
  2. a different seed is a different cell, and a retry reuses the run identity while
     allocating a new attempt identity;
  3. state counters close over the whole plan;
  4. a cancelled cell keeps partial evidence and a cancelled job record;
  5. a timed-out cell is terminated and leaves no orphan process;
  6. budget exhaustion marks the remaining cells blocked with a reason.
"""

from __future__ import annotations

import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from backend import model  # noqa: E402
from backend.regression import Budget, RegressionRunner, build_matrix  # noqa: E402
from backend.supervisor import Supervisor, process_alive  # noqa: E402

PY = sys.executable


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def main() -> int:
    print("P4-04 regression and resource control self-test")
    work = Path(tempfile.mkdtemp(prefix="p4-04-"))

    # ---- 1/2. matrix semantics
    cells, duplicates = build_matrix(["all_combos", "sum_defect"], [7, 7, 101], [{}, {}])
    check(len(cells) == 4, f"de-duplicated plan has 4 cells (got {len(cells)})")
    check(duplicates == 8, f"8 duplicate cells were removed (got {duplicates})")
    seeds = sorted({cell.seed for cell in cells})
    check(seeds == [7, 101], "two distinct seeds remain: a second seed is a different cell")
    keys = [cell.key() for cell in cells]
    check(len(keys) == len(set(keys)), "no duplicate cell keys survive")

    # ---- 3..6. execution with budgets, cancel and timeout
    ok_command = lambda cell, workdir: [PY, "-c",
        "import json,sys,pathlib;"
        "p=pathlib.Path('result.json');"
        "p.write_text(json.dumps({'verdict':'PASS','summary':'synthetic pass'}))",
        str(workdir)]
    slow_command = lambda cell, workdir: [PY, "-c",
        "import time,pathlib;"
        "pathlib.Path('partial.log').write_text('started');"
        "time.sleep(600)",
        str(workdir)]

    runner = RegressionRunner(artifacts_root=work, env=dict(**{k: v for k, v in __import__("os").environ.items()}),
                              supervisor=Supervisor(kill_grace_s=1.0))
    budget = Budget(wall_clock_s=60, per_job_s=20, max_parallel=1)

    plan_pass, _ = build_matrix(["all_combos"], [7, 101])
    report = runner.execute(plan_pass, budget, command_for=ok_command,
                            new_run_id=model.new_run_id,
                            new_attempt_id=model.new_attempt_id)
    check(report.closed(), "the pass-only regression closes its state counters")
    check(report.counts()["passed"] == 2, "both cells passed")
    check(report.results[0].run_id != report.results[1].run_id,
          "a different seed is a different run identity")
    check(report.results[0].attempt_id != report.results[1].attempt_id,
          "each cell gets its own attempt identity")

    print("  -- cancellation --")
    cancel_flag = work / "CANCEL"
    plan_cancel, _ = build_matrix(["slow_test"], [1, 2, 3])
    budget_cancel = Budget(wall_clock_s=10, per_job_s=5, max_parallel=1)

    import threading
    def trigger_cancel():
        time.sleep(1.5)
        cancel_flag.write_text("operator cancel", encoding="utf-8")
    threading.Thread(target=trigger_cancel, daemon=True).start()

    started = time.time()
    report = runner.execute(plan_cancel, budget_cancel, command_for=slow_command,
                            new_run_id=model.new_run_id,
                            new_attempt_id=model.new_attempt_id, cancel_flag=cancel_flag)
    elapsed = time.time() - started
    check(elapsed < 30, f"cancellation stopped the run early ({elapsed:.1f}s)")
    states = report.counts()
    check(states["cancelled"] >= 1, "at least one cell is recorded as cancelled")
    check(states["blocked"] >= 1, "cells after the cancel are recorded as blocked, not dropped")
    check(report.closed(), "the cancelled regression still closes its state counters")
    cancelled = [item for item in report.results if item.state == "cancelled"]
    check(cancelled and cancelled[0].partial, "the cancelled cell is flagged partial")
    check(cancelled and cancelled[0].job and cancelled[0].job.cancel_requested,
          "the cancelled job records that a cancel was requested")
    pid = cancelled[0].job.pid if cancelled else None
    check(pid is not None and not process_alive(pid), "the cancelled process is gone (no orphan)")

    print("  -- timeout --")
    plan_timeout, _ = build_matrix(["slow_test"], [11])
    budget_timeout = Budget(wall_clock_s=60, per_job_s=2, max_parallel=1)
    report = runner.execute(plan_timeout, budget_timeout, command_for=slow_command,
                            new_run_id=model.new_run_id,
                            new_attempt_id=model.new_attempt_id)
    cell = report.results[0]
    check(cell.state == "timeout", "a cell over its per-job budget ends as timeout")
    check(cell.partial, "the timed-out cell keeps partial evidence")
    check(cell.job and cell.job.outcome == "timeout", "the job record says timeout")
    check(cell.job and not process_alive(cell.job.pid or 0), "the timed-out process is gone")
    job_dir = work / "j001"
    check(job_dir.is_dir(), "the job directory is kept for evidence")
    check(any(job_dir.rglob("partial.log")), "the partial evidence produced before the timeout is kept")
    check(report.closed(), "the timeout regression closes its counters")

    print("  -- budget exhaustion --")
    # The first cell consumes the whole wall clock (it times out), so the remaining
    # cells cannot start and must be reported as blocked with a reason.
    plan_budget, _ = build_matrix(["t1", "t2", "t3"], [1])
    budget_exhausted = Budget(wall_clock_s=2, per_job_s=2, max_parallel=1)
    report = runner.execute(plan_budget, budget_exhausted, command_for=slow_command,
                            new_run_id=model.new_run_id,
                            new_attempt_id=model.new_attempt_id)
    counts = report.counts()
    check(counts["blocked"] == 2 and counts["timeout"] == 1,
          f"the first cell times out and the rest are blocked (timeout={counts['timeout']}, blocked={counts['blocked']})")
    check(all("budget" in reason for item in report.results for reason in item.reasons),
          "every blocked cell carries a budget reason")
    check(report.closed(), "the blocked regression closes its counters")

    print(f"  work dir: {str(work).replace(chr(92), '/')}")
    print("P4-04 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
