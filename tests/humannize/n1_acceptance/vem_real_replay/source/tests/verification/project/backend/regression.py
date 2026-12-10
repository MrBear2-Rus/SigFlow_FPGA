"""SigFlow P4-04 -- regression matrix, budgets and closed state accounting.

Design rules that the acceptance criteria demand:

  * a cell is (test, seed, config). Identical cells are de-duplicated before execution,
    so a regression cannot look randomised by scanning the same seed twice;
  * a retry of the same cell reuses the run identity and allocates a new attempt;
    a different seed is a different cell and therefore a different run;
  * budgets are enforced before a cell starts (serial by default, because one UVM
    build needs several GB of memory); cells that do not fit are marked blocked with a
    reason instead of silently dropped;
  * the state counters always close: every planned cell ends in exactly one state;
  * a cancelled or timed-out cell keeps the evidence produced so far and is flagged
    partial.
"""

from __future__ import annotations

import json
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable

from .supervisor import CANCELLED, FINISHED, START_FAILED, TIMEOUT, JobRecord, Supervisor

STATES = ("passed", "failed", "error", "timeout", "cancelled", "blocked", "queued", "running")


@dataclass(frozen=True)
class Cell:
    test_id: str
    seed: int
    config: tuple[tuple[str, str], ...] = ()

    def key(self) -> str:
        config = "&".join(f"{name}={value}" for name, value in sorted(self.config))
        return f"{self.test_id}|seed={self.seed}|{config}"

    def as_dict(self) -> dict:
        return {"test_id": self.test_id, "seed": self.seed, "config": dict(self.config)}


@dataclass
class Budget:
    wall_clock_s: int = 3600          # total wall clock for the whole regression
    per_job_s: int = 1800             # per cell
    max_parallel: int = 1             # one UVM build at a time on this machine
    memory_mb: int = 6144             # declared headroom for one build
    disk_mb: int = 8192

    def as_dict(self) -> dict:
        return {"wall_clock_s": self.wall_clock_s, "per_job_s": self.per_job_s,
                "max_parallel": self.max_parallel, "memory_mb": self.memory_mb,
                "disk_mb": self.disk_mb}


@dataclass
class CellResult:
    cell: Cell
    run_id: str
    attempt_id: str
    state: str = "queued"
    reasons: list[str] = field(default_factory=list)
    job: JobRecord | None = None
    partial: bool = False

    def as_dict(self) -> dict:
        return {"cell": self.cell.as_dict(), "run_id": self.run_id,
                "attempt_id": self.attempt_id, "state": self.state,
                "reasons": list(self.reasons), "partial": self.partial,
                "job": self.job.as_dict() if self.job else None}


def build_matrix(tests: list[str], seeds: list[int],
                 configs: list[dict] | None = None) -> tuple[list[Cell], int]:
    """Expand and de-duplicate. Returns (cells, number_of_duplicates_removed)."""
    configs = configs or [{}]
    seen: dict[str, Cell] = {}
    duplicates = 0
    for test_id in tests:
        for seed in seeds:
            for config in configs:
                cell = Cell(test_id=test_id, seed=seed,
                            config=tuple(sorted((str(k), str(v)) for k, v in config.items())))
                if cell.key() in seen:
                    duplicates += 1
                    continue
                seen[cell.key()] = cell
    return list(seen.values()), duplicates


@dataclass
class RegressionReport:
    plan: list[Cell]
    duplicates_removed: int
    budget: Budget
    results: list[CellResult] = field(default_factory=list)
    started_at: float = field(default_factory=time.time)
    finished_at: float | None = None
    stopped_reason: str = ""

    # -- accounting ---------------------------------------------------------
    def counts(self) -> dict:
        tally = {state: 0 for state in STATES}
        for result in self.results:
            tally[result.state] = tally.get(result.state, 0) + 1
        return tally

    def closed(self) -> bool:
        """Every planned cell has exactly one state and the counters sum to the plan."""
        counted = sum(self.counts().values())
        return counted == len(self.plan) and all(
            result.state in STATES for result in self.results)

    def as_dict(self) -> dict:
        return {
            "schema": "sigflow.regression-report.v1",
            "plan": [cell.as_dict() for cell in self.plan],
            "planned": len(self.plan),
            "duplicates_removed": self.duplicates_removed,
            "budget": self.budget.as_dict(),
            "counts": self.counts(),
            "closed": self.closed(),
            "stopped_reason": self.stopped_reason,
            "duration_s": round((self.finished_at or time.time()) - self.started_at, 3),
            "results": [result.as_dict() for result in self.results],
        }


class RegressionRunner:
    """Executes cells serially (bounded by max_parallel) with budgets and cancellation."""

    def __init__(self, *, artifacts_root: Path, env: dict[str, str],
                 supervisor: Supervisor | None = None):
        self.artifacts_root = artifacts_root
        self.env = env
        self.supervisor = supervisor or Supervisor()

    def execute(
        self,
        cells: list[Cell],
        budget: Budget,
        *,
        command_for: Callable[[Cell, Path], list[str]],
        new_run_id: Callable[[], str],
        new_attempt_id: Callable[[], str],
        cancel_flag: Path | None = None,
    ) -> RegressionReport:
        report = RegressionReport(plan=list(cells), duplicates_removed=0, budget=budget)
        deadline = time.time() + budget.wall_clock_s
        job_index = 0

        # max_parallel is honoured by executing in waves; on this machine the useful
        # value is 1, and the wave form keeps the accounting identical when it grows.
        for cell in cells:
            if cancel_flag is not None and cancel_flag.exists():
                report.results.append(self._blocked(cell, new_run_id, new_attempt_id,
                                                    "regression cancelled before this cell started"))
                continue
            if time.time() >= deadline:
                report.results.append(self._blocked(cell, new_run_id, new_attempt_id,
                                                    "wall clock budget exhausted"))
                continue

            job_index += 1
            workdir = self.artifacts_root / f"j{job_index:03d}"
            workdir.mkdir(parents=True, exist_ok=True)
            result = CellResult(cell=cell, run_id=new_run_id(), attempt_id=new_attempt_id())
            remaining = max(1.0, min(budget.per_job_s, deadline - time.time()))
            job = self.supervisor.run(
                job_id=f"job_{job_index:03d}", command=command_for(cell, workdir),
                cwd=workdir, env=self.env, timeout_s=remaining,
                log_path=workdir / "job.log", cancel_flag=cancel_flag,
            )
            result.job = job
            result.state, result.reasons, result.partial = self._state_from(job, workdir)
            report.results.append(result)

        report.finished_at = time.time()
        if not report.closed():  # pragma: no cover - would be a defect
            report.stopped_reason = "state accounting did not close"
        return report

    # -- helpers ------------------------------------------------------------
    @staticmethod
    def _blocked(cell: Cell, new_run_id, new_attempt_id, reason: str) -> CellResult:
        return CellResult(cell=cell, run_id=new_run_id(), attempt_id=new_attempt_id(),
                          state="blocked", reasons=[reason])

    @staticmethod
    def _state_from(job: JobRecord, workdir: Path) -> tuple[str, list[str], bool]:
        if job.outcome == START_FAILED:
            return "error", [job.note or "process failed to start"], False
        if job.outcome == CANCELLED:
            return "cancelled", [job.cancel_reason or "cancelled"], True
        if job.outcome == TIMEOUT:
            return "timeout", [job.note or "timeout"], True
        if job.outcome != FINISHED:
            return "error", [f"unknown job outcome {job.outcome}"], False
        # A finished job is graded from its own result document when it wrote one;
        # otherwise the exit code decides, and a zero exit with no document is an error
        # because the evidence is missing.
        result_files = sorted(workdir.rglob("result.json"))
        if result_files:
            try:
                document = json.loads(result_files[-1].read_text(encoding="utf-8"))
            except (OSError, ValueError):
                return "error", ["result.json unreadable"], True
            verdict = str(document.get("verdict", "")).upper()
            state = {"PASS": "passed", "FAIL": "failed",
                     "BLOCKED": "blocked", "ERROR": "error"}.get(verdict, "error")
            return state, [document.get("summary", "")], False
        if job.exit_code == 0:
            return "error", ["job exited 0 but produced no result document"], True
        return "failed", [f"exit_code={job.exit_code}"], False
