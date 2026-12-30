"""SigFlow P4-02 -- verification domain model (Build/Test/Run/Attempt/Job/Artifact/Revision).

Identity rules enforced here:

  * run_id identifies the request and survives retries;
  * attempt_id identifies one execution and is always freshly allocated, so a retry of
    identical inputs still has a distinct execution identity;
  * job_id identifies the scheduling unit and is never returned where a run or attempt
    id is expected;
  * domain errors are values inside the document, never exceptions escaping it.

The adapter `run_from_project_result` maps the execution engine's existing
result.json into this model, which is how the old contract keeps working while the new
one is introduced.
"""

from __future__ import annotations

import hashlib
import re
import uuid
from dataclasses import dataclass, field
from datetime import datetime, timezone

RUN_ID_RE = re.compile(r"^run_[0-9a-f]{16,64}$")
ATTEMPT_ID_RE = re.compile(r"^attempt_[0-9a-f]{16,64}$")
JOB_ID_RE = re.compile(r"^job_[0-9a-f]{16,64}$")
BUILD_ID_RE = re.compile(r"^build_[0-9a-f]{16,64}$")

STATES = {"queued", "running", "passed", "failed", "error", "cancelled", "blocked", "timeout"}
STAGES = {"none", "build", "elaboration", "cpp", "run"}
ERROR_CODES = {
    "build_syntax", "build_unsupported", "build_cpp", "build_tool",
    "run_runtime", "run_timeout", "run_cancelled",
    "uvm_fatal", "uvm_error", "sva_failure", "scoreboard_failure",
    "artifact_incomplete", "toolchain_missing", "domain_rejected",
}
ARTIFACT_KINDS = {"log", "build_log", "run_log", "wave", "coverage", "report", "result", "manifest", "junit"}


class DomainError(ValueError):
    """Raised only for programming errors in the model, never for a verification failure."""


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def new_run_id() -> str:
    return "run_" + uuid.uuid4().hex


def new_attempt_id() -> str:
    return "attempt_" + uuid.uuid4().hex


def new_job_id() -> str:
    return "job_" + uuid.uuid4().hex


def new_build_id() -> str:
    return "build_" + uuid.uuid4().hex


def _require(pattern: re.Pattern, value: str, what: str) -> None:
    if not isinstance(value, str) or not pattern.match(value):
        raise DomainError(f"{what} has the wrong identity shape: {value!r}")


# ---------------------------------------------------------------------------
# value objects
# ---------------------------------------------------------------------------
@dataclass
class Revision:
    case_id: str
    design_sources_digest: str
    project_sha256: str
    verilator_version: str
    verilator_sha256: str
    cxx_version: str
    uvm_revision: str
    fingerprint_digest: str = ""
    mutant: str | None = None
    packages_digest: str = ""
    properties_digest: str = ""

    def as_dict(self) -> dict:
        return {
            "design": {"case_id": self.case_id,
                       "sources_digest": self.design_sources_digest,
                       "mutant": self.mutant},
            "verification": {"project_sha256": self.project_sha256,
                             "packages_digest": self.packages_digest,
                             "properties_digest": self.properties_digest},
            "toolchain": {"verilator_version": self.verilator_version,
                          "verilator_sha256": self.verilator_sha256,
                          "cxx_version": self.cxx_version,
                          "uvm_revision": self.uvm_revision,
                          "fingerprint_digest": self.fingerprint_digest},
        }


@dataclass
class Artifact:
    kind: str
    path: str
    sha256: str | None = None
    bytes: int | None = None
    complete: bool = True
    expected: bool = False
    note: str = ""

    def __post_init__(self):
        if self.kind not in ARTIFACT_KINDS:
            raise DomainError(f"unknown artifact kind: {self.kind}")

    def as_dict(self) -> dict:
        return {"kind": self.kind, "path": self.path, "sha256": self.sha256,
                "bytes": self.bytes, "complete": self.complete,
                "expected": self.expected, "note": self.note}


@dataclass
class VerificationError:
    code: str
    stage: str
    message: str
    detail: str = ""
    evidence: list[str] = field(default_factory=list)
    identity: dict = field(default_factory=dict)

    def __post_init__(self):
        if self.code not in ERROR_CODES:
            raise DomainError(f"unknown error code: {self.code}")
        if self.stage not in STAGES:
            raise DomainError(f"unknown stage: {self.stage}")

    def as_dict(self) -> dict:
        return {"code": self.code, "stage": self.stage, "message": self.message,
                "detail": self.detail, "evidence": list(self.evidence),
                "identity": dict(self.identity)}


@dataclass
class Attempt:
    attempt_id: str
    run_id: str
    state: str
    stage: str = "none"
    seed: int | None = None
    inputs_digest: str = ""
    toolchain_digest: str = ""
    cache: dict = field(default_factory=dict)
    started_at: str = field(default_factory=_now)
    finished_at: str | None = None
    errors: list[VerificationError] = field(default_factory=list)
    job_id: str | None = None
    artifacts: list[Artifact] = field(default_factory=list)

    def __post_init__(self):
        _require(ATTEMPT_ID_RE, self.attempt_id, "attempt_id")
        _require(RUN_ID_RE, self.run_id, "run_id")
        if self.state not in STATES:
            raise DomainError(f"unknown state: {self.state}")
        if self.stage not in STAGES:
            raise DomainError(f"unknown stage: {self.stage}")
        if self.job_id is not None:
            _require(JOB_ID_RE, self.job_id, "job_id")

    def as_dict(self) -> dict:
        return {"attempt_id": self.attempt_id, "run_id": self.run_id, "job_id": self.job_id,
                "state": self.state, "stage": self.stage, "seed": self.seed,
                "inputs_digest": self.inputs_digest, "toolchain_digest": self.toolchain_digest,
                "cache": dict(self.cache), "started_at": self.started_at,
                "finished_at": self.finished_at,
                "errors": [item.as_dict() for item in self.errors]}


@dataclass
class Run:
    run_id: str
    revision: Revision
    build_id: str
    build_key: str
    test_id: str
    uvm_test: str
    seed: int | None = None
    config: dict = field(default_factory=dict)
    attempts: list[Attempt] = field(default_factory=list)
    created_at: str = field(default_factory=_now)
    finished_at: str | None = None
    cache_hit: bool = False

    def __post_init__(self):
        _require(RUN_ID_RE, self.run_id, "run_id")
        _require(BUILD_ID_RE, self.build_id, "build_id")

    # -- identity -----------------------------------------------------------
    def start_attempt(self, *, job_id: str | None = None, seed: int | None = None,
                      inputs_digest: str = "", toolchain_digest: str = "",
                      cache: dict | None = None) -> Attempt:
        """A retry of identical inputs still gets a fresh attempt identity."""
        attempt = Attempt(
            attempt_id=new_attempt_id(), run_id=self.run_id, state="running",
            seed=self.seed if seed is None else seed,
            inputs_digest=inputs_digest, toolchain_digest=toolchain_digest,
            cache=dict(cache or {}), job_id=job_id,
        )
        self.attempts.append(attempt)
        return attempt

    @property
    def state(self) -> str:
        return self.attempts[-1].state if self.attempts else "queued"

    @property
    def latest_attempt(self) -> Attempt | None:
        return self.attempts[-1] if self.attempts else None

    def artifacts(self) -> list[Artifact]:
        return [item for attempt in self.attempts for item in attempt.artifacts]

    def errors(self) -> list[VerificationError]:
        return [item for attempt in self.attempts for item in attempt.errors]

    def as_dict(self) -> dict:
        return {
            "schema": "sigflow.verification-run.v1",
            "run_id": self.run_id,
            "job_id": self.latest_attempt.job_id if self.latest_attempt else None,
            "revision": self.revision.as_dict(),
            "build": {"build_id": self.build_id, "key": self.build_key, "cache_hit": self.cache_hit},
            "test": {"test_id": self.test_id, "uvm_test": self.uvm_test,
                     "seed": self.seed, "config": dict(self.config)},
            "state": self.state,
            "attempts": [item.as_dict() for item in self.attempts],
            "artifacts": [item.as_dict() for item in self.artifacts()],
            "errors": [item.as_dict() for item in self.errors()],
            "created_at": self.created_at,
            "finished_at": self.finished_at,
        }


# ---------------------------------------------------------------------------
# adapter: execution-engine result.json -> domain model
# ---------------------------------------------------------------------------
_STATE_MAP = {
    "PASS": "passed",
    "FAIL": "failed",
    "ERROR": "error",
    "BLOCKED": "blocked",
    "TIMEOUT": "timeout",
    "CANCELLED": "cancelled",
}

_REASON_CODES = [
    ("build_failed", "build_syntax"), ("build_timeout", "build_tool"),
    ("timeout", "run_timeout"), ("no_process_exit", "run_runtime"),
]


def _code_for(reasons: list[str], stage: str) -> str:
    for reason in reasons:
        for prefix, code in _REASON_CODES:
            if reason.startswith(prefix):
                return code
    if stage == "cpp":
        return "build_cpp"
    if stage == "elaboration":
        return "build_unsupported"
    if stage == "build":
        return "build_syntax"
    if stage == "run":
        return "run_runtime"
    return "domain_rejected"


def run_from_project_result(result: dict, *, run_id: str | None = None) -> dict:
    """Map one engine attempt record into the v1 run document.

    The mapping is total for the fields the engine guarantees and records what it
    cannot know (for example a per-scenario job id) as null instead of inventing it.
    """
    toolchain = result.get("toolchain", {})
    tool = result.get("tool", {})
    revision = Revision(
        case_id=result.get("case_id", ""),
        design_sources_digest=_digest(result.get("builds", [{}])[0].get("sources_sha256", {})),
        project_sha256=result.get("project_sha256", ""),
        verilator_version=tool.get("verilator_version") or toolchain.get("verilator", {}).get("version", ""),
        verilator_sha256=tool.get("verilator_sha256") or toolchain.get("verilator", {}).get("sha256", ""),
        cxx_version=tool.get("cxx_version") or toolchain.get("cxx", {}).get("version", ""),
        uvm_revision=tool.get("uvm_revision") or toolchain.get("uvm", {}).get("version", ""),
        fingerprint_digest=toolchain.get("fingerprint_digest", ""),
    )

    builds = result.get("builds", [{}])
    first_build = builds[0] if builds else {}
    cache = first_build.get("cache", {})
    run = Run(
        run_id=run_id or new_run_id(),
        revision=revision,
        build_id=new_build_id(),
        build_key=cache.get("key", ""),
        test_id=result.get("case_id", ""),
        uvm_test=(result.get("scenarios") or [{}])[0].get("test", ""),
        seed=result.get("seed"),
        cache_hit=bool(cache.get("hit", False)),
        created_at=result.get("started_at_utc") or _now(),
        finished_at=result.get("finished_at_utc"),
    )

    for scenario in result.get("scenarios", []):
        attempt = run.start_attempt(
            seed=result.get("seed"),
            inputs_digest=cache.get("key", ""),
            toolchain_digest=toolchain.get("fingerprint_digest", ""),
            cache={"key": cache.get("key", ""), "hit": bool(cache.get("hit", False)),
                   "reason": cache.get("reason", "")},
        )
        status = scenario.get("status", "")
        attempt.state = _STATE_MAP.get("PASS" if status == "PASS" else "FAIL", "failed")
        attempt.stage = scenario.get("stage") or first_build.get("stage") or "none"
        attempt.finished_at = result.get("finished_at_utc")
        reasons = scenario.get("reasons", []) or []
        if attempt.state != "passed":
            code = _code_for(reasons, attempt.stage)
            attempt.errors.append(VerificationError(
                code=code, stage=attempt.stage,
                message="; ".join(reasons) or "scenario did not match its expected outcome",
                evidence=[scenario.get("run_log")] if scenario.get("run_log") else [],
                identity={"checker": (scenario.get("scoreboards") or [{}])[0].get("scope", "")},
            ))
        for key, kind, expected in (
            ("run_log", "run_log", True),
            ("wave", "wave", False),
            ("coverage_dat", "coverage", False),
        ):
            path = scenario.get(key)
            attempt.artifacts.append(Artifact(
                kind=kind, path=path or "", sha256=None, bytes=scenario.get(f"{key}_bytes"),
                complete=bool(path), expected=expected,
                note="" if path else "not produced by this stage/profile",
            ))
    return run.as_dict()


def _digest(mapping: dict) -> str:
    payload = "&".join(f"{key}={value}" for key, value in sorted(mapping.items()))
    return hashlib.sha256(payload.encode("utf-8")).hexdigest().upper() if payload else ""
