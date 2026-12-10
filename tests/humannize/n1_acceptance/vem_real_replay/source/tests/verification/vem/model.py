"""SigFlow P6-01 -- Verification Engineering Model (VEM) data types.

The VEM is the agent-facing model of a verification project. Its rules come straight
from the task's acceptance criteria:

  * every reference carries the revision it was resolved against and whether it is
    complete, so an agent cannot quote a stale or truncated artifact as fact;
  * a fabricated reference is refused explicitly, never silently resolved to something
    close by;
  * unknowns and hypotheses are first-class records: a guess is never promoted to a
    root cause, and an unresolved question stays visible until evidence settles it.

Authorization mirrors the product gateway (see core/src/eda-agent-gateway): an agent
token may read and request grants, but it may never issue one; only the UI token can.
"""

from __future__ import annotations

import hashlib
import re
from dataclasses import dataclass, field
from datetime import datetime, timezone

REF_ID_RE = re.compile(r"^ref_[0-9a-f]{16,64}$")
PROBLEM_ID_RE = re.compile(r"^prob_[0-9a-f]{16,64}$")
EVIDENCE_ID_RE = re.compile(r"^ev_[0-9a-f]{16,64}$")
GRANT_ID_RE = re.compile(r"^grant_[0-9a-f]{16,64}$")
SNAPSHOT_ID_RE = re.compile(r"^snap_[0-9a-f]{16,64}$")

EVIDENCE_KINDS = {
    "log_lines",        # a line range of a run log
    "wave_slice",       # a time window of a waveform
    "coverage_group",   # a covergroup and its bins
    "debug_link",       # a P5-01 failure link
    "build_record",     # a build record with its cache key
    "report",           # a machine-readable report document
    "spec_clause",      # a clause of the verification plan / requirement
}

CAPABILITIES = {
    "read:projects", "read:tests", "read:runs", "read:logs", "read:wave",
    "read:coverage", "read:problems", "write:proposals", "run:verification",
}


class VemError(RuntimeError):
    """A refusal: the request cannot be served and the reason is reportable."""

    def __init__(self, code: str, message: str, *, detail: dict | None = None):
        super().__init__(message)
        self.code = code
        self.message = message
        self.detail = detail or {}

    def as_dict(self) -> dict:
        return {"code": self.code, "message": self.message, "detail": self.detail}


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def short_hash(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:16]


@dataclass(frozen=True)
class Revision:
    """What a reference was resolved against."""

    case_id: str
    attempt_id: str
    project_sha256: str = ""
    toolchain_digest: str = ""

    def as_dict(self) -> dict:
        return {"case_id": self.case_id, "attempt_id": self.attempt_id,
                "project_sha256": self.project_sha256,
                "toolchain_digest": self.toolchain_digest}


@dataclass
class Evidence:
    """One quotable observation, with the revision it belongs to and completeness."""

    kind: str
    revision: Revision
    evidence_id: str = ""
    path: str = ""
    locator: dict = field(default_factory=dict)   # line range / time range / bin name
    complete: bool = True
    digest: str | None = None
    note: str = ""
    extra: dict = field(default_factory=dict)

    def __post_init__(self):
        if self.kind not in EVIDENCE_KINDS:
            raise VemError("bad_evidence_kind", f"unknown evidence kind: {self.kind}")
        if not self.evidence_id:
            self.evidence_id = "ev_" + short_hash(
                f"{self.kind}|{self.revision.case_id}|{self.revision.attempt_id}|"
                f"{self.path}|{sorted(self.locator.items())}")
        if not EVIDENCE_ID_RE.match(self.evidence_id):
            raise VemError("bad_evidence_id", f"malformed evidence id: {self.evidence_id}")

    def as_dict(self) -> dict:
        return {
            "evidence_id": self.evidence_id,
            "kind": self.kind,
            "revision": self.revision.as_dict(),
            "path": self.path,
            "locator": dict(self.locator),
            "complete": self.complete,
            "digest": self.digest,
            "note": self.note,
            "extra": dict(self.extra),
        }


@dataclass
class Unknown:
    """An open question. Never converted into a fact by repetition."""

    question: str
    domain: str = "verification"
    severity: str = "medium"
    probes: list[str] = field(default_factory=list)
    evidence_ids: list[str] = field(default_factory=list)
    status: str = "open"

    def as_dict(self) -> dict:
        return {"question": self.question, "domain": self.domain, "severity": self.severity,
                "probes": list(self.probes), "evidence_ids": list(self.evidence_ids),
                "status": self.status}


@dataclass
class Hypothesis:
    """A candidate cause under test: explicitly not a root cause."""

    claim: str
    evidence_for: list[str] = field(default_factory=list)
    evidence_against: list[str] = field(default_factory=list)
    probe: str = ""
    status: str = "testing"

    def as_dict(self) -> dict:
        return {"claim": self.claim, "status": self.status, "probe": self.probe,
                "evidence_for": list(self.evidence_for),
                "evidence_against": list(self.evidence_against)}


@dataclass
class Problem:
    """A verification problem: something the project must explain or fix."""

    problem_id: str
    title: str
    kind: str                      # failing_test | coverage_gap | defect_detected | build_failure
    revision: Revision
    severity: str = "medium"
    evidence: list[Evidence] = field(default_factory=list)
    unknowns: list[Unknown] = field(default_factory=list)
    hypotheses: list[Hypothesis] = field(default_factory=list)
    context: dict = field(default_factory=dict)      # case metadata / component info

    def __post_init__(self):
        if not PROBLEM_ID_RE.match(self.problem_id):
            raise VemError("bad_problem_id", f"malformed problem id: {self.problem_id}")

    def as_dict(self) -> dict:
        return {
            "problem_id": self.problem_id,
            "title": self.title,
            "kind": self.kind,
            "severity": self.severity,
            "revision": self.revision.as_dict(),
            "evidence": [item.as_dict() for item in self.evidence],
            "unknowns": [item.as_dict() for item in self.unknowns],
            "hypotheses": [item.as_dict() for item in self.hypotheses],
            "context": dict(self.context),
            # A problem is never reported as solved by the model itself.
            "resolution": "open",
        }


@dataclass
class Grant:
    """Capability grant, same semantics as the product gateway's grant store."""

    grant_id: str
    project_id: str
    capabilities: list[str]
    issued_by: str                # "ui" only; an agent token may not issue
    expires_at: str = ""
    single_use: bool = False
    used: bool = False

    def __post_init__(self):
        if not GRANT_ID_RE.match(self.grant_id):
            raise VemError("bad_grant_id", f"malformed grant id: {self.grant_id}")
        for capability in self.capabilities:
            if capability not in CAPABILITIES:
                raise VemError("bad_capability", f"unknown capability: {capability}")

    def as_dict(self) -> dict:
        return {"grant_id": self.grant_id, "project_id": self.project_id,
                "capabilities": list(self.capabilities), "issued_by": self.issued_by,
                "expires_at": self.expires_at, "single_use": self.single_use,
                "used": self.used}
