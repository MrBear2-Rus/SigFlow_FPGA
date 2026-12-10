"""SigFlow P4-04 -- process supervision for verification jobs.

One job carries one attempt and must always end in a state the orchestrator can
account for: finished, timed out, cancelled, or failed to start. The rules that make
that true:

  * the child is started in its own process group/session, so a cancel reaches the
    whole tree (a Verilator build spawns make and cc1plus; killing only the parent
    leaves orphans);
  * a timeout is enforced by the supervisor, not by the child;
  * after the child returns, the group is swept so no descendant survives;
  * the job record keeps the pid and the reaped/cancel flags even after the process is
    gone, so a cancelled job is still auditable.
"""

from __future__ import annotations

import os
import signal
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path

CANCELLED = "cancelled"
FINISHED = "finished"
TIMEOUT = "timeout"
START_FAILED = "start_failed"


@dataclass
class JobRecord:
    job_id: str
    command: list[str]
    pid: int | None = None
    outcome: str = "queued"
    exit_code: int | None = None
    started_at: float | None = None
    finished_at: float | None = None
    cancel_requested: bool = False
    cancel_reason: str | None = None
    reaped: bool = False
    orphans_swept: int = 0
    partial_evidence: bool = False
    note: str = ""

    def as_dict(self) -> dict:
        return {
            "job_id": self.job_id,
            "command": self.command,
            "pid": self.pid,
            "outcome": self.outcome,
            "exit_code": self.exit_code,
            "duration_s": round((self.finished_at or time.time()) - self.started_at, 3)
            if self.started_at else None,
            "cancel_requested": self.cancel_requested,
            "cancel_reason": self.cancel_reason,
            "reaped": self.reaped,
            "orphans_swept": self.orphans_swept,
            "partial_evidence": self.partial_evidence,
            "note": self.note,
        }


class Supervisor:
    """Runs one command with a wall-clock budget, cancellation and tree cleanup."""

    def __init__(self, *, kill_grace_s: float = 2.0):
        self.kill_grace_s = kill_grace_s

    def run(self, job_id: str, command: list[str], *, cwd: Path, env: dict[str, str],
            timeout_s: float, log_path: Path, cancel_flag: Path | None = None) -> JobRecord:
        record = JobRecord(job_id=job_id, command=list(command))
        record.started_at = time.time()
        log_path.parent.mkdir(parents=True, exist_ok=True)

        kwargs: dict = {}
        if os.name == "nt":
            kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
        else:
            kwargs["start_new_session"] = True

        with log_path.open("wb") as sink:
            try:
                proc = subprocess.Popen(command, cwd=str(cwd), env=env,
                                        stdout=sink, stderr=subprocess.STDOUT, **kwargs)
            except (OSError, ValueError) as exc:
                record.outcome = START_FAILED
                record.note = f"{type(exc).__name__}: {exc}"
                record.finished_at = time.time()
                record.reaped = True
                return record

            record.pid = proc.pid
            record.outcome = FINISHED
            deadline = time.time() + max(1.0, timeout_s)
            try:
                while True:
                    code = proc.poll()
                    if code is not None:
                        record.exit_code = code
                        break
                    if cancel_flag is not None and cancel_flag.exists():
                        record.cancel_requested = True
                        record.cancel_reason = cancel_flag.read_text(encoding="utf-8").strip() or "cancel requested"
                        record.outcome = CANCELLED
                        record.partial_evidence = True
                        self._terminate_tree(proc)
                        record.exit_code = proc.poll()
                        break
                    if time.time() >= deadline:
                        record.outcome = TIMEOUT
                        record.partial_evidence = True
                        record.note = f"wall clock budget {timeout_s:.0f}s exceeded"
                        self._terminate_tree(proc)
                        record.exit_code = proc.poll()
                        break
                    time.sleep(0.2)
            except KeyboardInterrupt:  # pragma: no cover - interactive only
                record.outcome = CANCELLED
                record.cancel_reason = "operator interrupt"
                record.partial_evidence = True
                self._terminate_tree(proc)
                raise
            finally:
                record.orphans_swept = self._sweep_group(proc)
                record.reaped = True
                record.finished_at = time.time()
        return record

    # -- process tree -------------------------------------------------------
    def _terminate_tree(self, proc: subprocess.Popen) -> None:
        if proc.poll() is not None:
            return
        try:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
            else:
                os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
        except (OSError, subprocess.SubprocessError):
            pass
        try:
            proc.wait(timeout=self.kill_grace_s)
        except subprocess.TimeoutExpired:
            try:
                if os.name == "nt":
                    subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
                else:
                    os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except (OSError, subprocess.SubprocessError):
                pass

    def _sweep_group(self, proc: subprocess.Popen) -> int:
        """Return the number of descendants that had to be cleaned up."""
        if proc.poll() is None:
            self._terminate_tree(proc)
        if os.name == "nt":
            # taskkill /T already covered the tree; nothing else is enumerable cheaply.
            return 0
        try:
            os.killpg(os.getpgid(proc.pid), 0)
        except (ProcessLookupError, PermissionError, OSError):
            return 0
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            return 1
        except OSError:
            return 0


def process_alive(pid: int) -> bool:
    """Cross-platform liveness probe used by the orphan check."""
    if os.name == "nt":
        result = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"],
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                text=True, errors="replace", timeout=30)
        return str(pid) in result.stdout
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False
