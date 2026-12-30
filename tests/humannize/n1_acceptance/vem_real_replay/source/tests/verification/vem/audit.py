"""SigFlow P6-04 -- the controlled loop and its audit trail.

The loop is the deliverable: analyse a problem, propose the next test, validate it,
run it isolated, record what happened, and analyse again -- inside budgets, with an
append-only hash-chained journal so a later reader can verify that the record was not
edited after the fact.

Stop conditions are explicit, never implicit:

  * `budget`      -- the declared runs / wall clock are spent;
  * `forbidden`   -- the loop tried an action its authorization does not allow;
  * `evidence`    -- a cited artifact no longer matches its recorded digest;
  * `detected`    -- the defect the loop was asked to detect was detected;
  * `no_proposal` -- the analysis produced nothing actionable.

Nothing in the loop writes RTL, rewrites a project document, or edits a historical
result: the only writes are the proposal file and the run artifacts inside the isolated
workspace, and the audit journal.
"""

from __future__ import annotations

import hashlib
import json
import time
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

from .analyze import Analyzer
from .model import VemError
from .propose import Budget, Proposer
from .store import VemStore
from .tools import Vem

STOP_REASONS = ("budget", "forbidden", "evidence", "detected", "no_proposal", "error", "completed")


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def _digest(payload: dict) -> str:
    return hashlib.sha256(json.dumps(payload, sort_keys=True, ensure_ascii=False)
                          .encode("utf-8")).hexdigest().upper()


@dataclass
class JournalEntry:
    index: int
    step: str
    at: str
    payload: dict
    previous: str
    digest: str = ""

    def __post_init__(self):
        if not self.digest:
            self.digest = _digest({"index": self.index, "step": self.step, "at": self.at,
                                   "payload": self.payload, "previous": self.previous})

    def as_dict(self) -> dict:
        return {"index": self.index, "step": self.step, "at": self.at,
                "payload": self.payload, "previous": self.previous, "digest": self.digest}


class AuditJournal:
    """Append-only, hash-chained journal: editing a record breaks the chain."""

    def __init__(self):
        self.entries: list[JournalEntry] = []

    def append(self, step: str, payload: dict) -> JournalEntry:
        previous = self.entries[-1].digest if self.entries else "genesis"
        entry = JournalEntry(index=len(self.entries), step=step, at=_now(),
                             payload=payload, previous=previous)
        self.entries.append(entry)
        return entry

    def verify(self) -> tuple[bool, list[str]]:
        problems: list[str] = []
        previous = "genesis"
        for entry in self.entries:
            if entry.previous != previous:
                problems.append(f"entry {entry.index}: previous digest mismatch")
            expected = _digest({"index": entry.index, "step": entry.step, "at": entry.at,
                                "payload": entry.payload, "previous": entry.previous})
            if entry.digest != expected:
                problems.append(f"entry {entry.index}: payload was modified after it was recorded")
            previous = entry.digest
        return (not problems, problems)

    def as_dicts(self) -> list[dict]:
        return [entry.as_dict() for entry in self.entries]

    def write(self, path: Path) -> Path:
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("w", encoding="utf-8", newline="\n") as stream:
            for entry in self.entries:
                stream.write(json.dumps(entry.as_dict(), ensure_ascii=False) + "\n")
        return path

    @classmethod
    def load(cls, path: Path) -> "AuditJournal":
        journal = cls()
        for line in path.read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            document = json.loads(line)
            journal.entries.append(JournalEntry(
                index=document["index"], step=document["step"], at=document["at"],
                payload=document["payload"], previous=document["previous"],
                digest=document["digest"]))
        return journal


@dataclass
class LoopResult:
    case_id: str
    test_id: str
    stop_reason: str
    steps: int = 0
    journal: AuditJournal = field(default_factory=AuditJournal)
    proposals: list[dict] = field(default_factory=list)
    runs: list[dict] = field(default_factory=list)
    analyses: list[dict] = field(default_factory=list)
    detail: str = ""

    def as_dict(self) -> dict:
        chain_ok, problems = self.journal.verify()
        return {
            "schema": "sigflow.agent-loop.v1",
            "case_id": self.case_id,
            "test_id": self.test_id,
            "stop_reason": self.stop_reason,
            "detail": self.detail,
            "steps": self.steps,
            "journal_entries": len(self.journal.entries),
            "journal_verified": chain_ok,
            "journal_problems": problems,
            "analyses": self.analyses,
            "proposals": self.proposals,
            "runs": self.runs,
        }


class AgentLoop:
    """Analyse -> propose -> validate -> run -> analyse, inside budgets."""

    def __init__(self, vem: Vem, store: VemStore, proposer: Proposer | None = None):
        self.vem = vem
        self.store = store
        self.analyzer = Analyzer(vem, store)
        self.proposer = proposer or Proposer()

    def run(self, case_id: str, test_id: str, workspace: Path, *,
            runs: int = 1, wall_clock_s: int = 1800, mutation: str = "",
            max_tokens: int = 0, tokens_spent: int = 0,
            cxx_flags: str = "-O1 -Wa,-mbig-obj") -> LoopResult:
        result = LoopResult(case_id=case_id, test_id=test_id, stop_reason="error")
        result.journal.append("start", {"case_id": case_id, "test_id": test_id,
                                        "budget": {"runs": runs, "wall_clock_s": wall_clock_s,
                                                    "max_tokens": max_tokens,
                                                    "tokens_spent": tokens_spent},
                                        "code_mutation": mutation or None})
        if mutation:
            # an intentional code change invalidates the evidence the analysis rests on;
            # the loop must stop instead of reasoning over a stale citation
            result.stop_reason = "evidence"
            result.detail = f"the tree was modified ({mutation}); recorded evidence no longer applies"
            result.journal.append("stop", {"reason": result.stop_reason, "detail": result.detail})
            return result

        budget = Budget(max_runs=runs, wall_clock_s=wall_clock_s, max_tokens=max_tokens)
        if tokens_spent:
            # the caller reports what its model spent before the loop starts
            budget.consume_tokens(tokens_spent)
        for round_index in range(1, runs + 2):
            try:
                analysis = self.analyzer.analyze(case_id, test_id)
            except VemError as error:
                result.stop_reason = "no_proposal" if error.code in ("unknown_scenario",) else "error"
                result.detail = error.message
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result
            result.analyses.append(analysis.as_dict())
            result.journal.append("analysis", {
                "problem_id": analysis.problem_id,
                "candidates": [item.claim for item in analysis.candidates],
                "unknowns": [unknown.question for unknown in analysis.unknowns]})
            result.steps += 1

            if not analysis.candidates:
                result.stop_reason = "no_proposal"
                result.detail = "the analysis produced no actionable candidate"
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result

            mutant = analysis.signature.get("mutant") or self._mutant_for(case_id, test_id)
            if not mutant:
                result.stop_reason = "no_proposal"
                result.detail = "no mutant is associated with this scenario"
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result

            try:
                proposal = self.proposer.propose_defect_probe(case_id, mutant, seed=101 + round_index)
            except VemError as error:
                result.stop_reason = "no_proposal"
                result.detail = error.message
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result
            checks = self.proposer.validate(proposal)
            result.proposals.append({**proposal.as_dict(),
                                     "checks": [check.as_dict() for check in checks]})
            result.journal.append("proposal", {
                "proposal_id": proposal.proposal_id,
                "checks": {check.name: check.ok for check in checks}})
            result.steps += 1
            if not all(check.ok for check in checks):
                result.stop_reason = "forbidden"
                result.detail = ("the proposal failed static validation: "
                                 + ", ".join(check.name for check in checks if not check.ok))
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result

            if not budget.can_run():
                result.stop_reason = "budget"
                result.detail = "the run budget is spent"
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail,
                                               "budget": budget.as_dict()})
                return result

            run = self.proposer.run(proposal, workspace / f"round{round_index}", budget,
                                    cxx_flags=cxx_flags)
            result.runs.append(run)
            result.journal.append("run", {
                "proposal_id": proposal.proposal_id,
                "verdict": run.get("verdict"),
                "detected": run.get("detected"),
                "attempt": run.get("attempt"),
                "design_unchanged": run.get("design_unchanged")})
            result.steps += 1

            if run.get("verdict") == "accepted" and run.get("detected"):
                result.stop_reason = "detected"
                result.detail = (f"the proposal detected the defect on attempt "
                                 f"{run.get('scenario')} ({run.get('scenario_status')})")
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result
            if not budget.can_run():
                result.stop_reason = "budget"
                result.detail = "the run budget is spent without detecting the defect"
                result.journal.append("stop", {"reason": result.stop_reason,
                                               "detail": result.detail})
                return result

        result.stop_reason = "budget"
        result.detail = "the loop reached its round limit"
        result.journal.append("stop", {"reason": result.stop_reason, "detail": result.detail})
        return result

    def _mutant_for(self, case_id: str, test_id: str) -> str:
        project = self.store.project(case_id)
        for item in project.get("tests", []):
            if item.get("id") == test_id:
                return item.get("mutant") or ""
        return ""
