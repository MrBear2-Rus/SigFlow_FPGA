"""SigFlow P4-03 -- artifact registration, completeness and verdict rules.

Artifacts are evidence, never verdict inputs, but their *absence* can be a verdict:

  * every registered artifact carries kind, path, sha256, size and a completeness flag;
  * what is expected depends on the stage and the profile, so a compile-stage failure
    is not required to produce a waveform that could never exist;
  * a successful run that is missing an expected report does not pass;
  * a zero exit code with UVM errors is still a failure (the process succeeded, the
    verification did not).
"""

from __future__ import annotations

import hashlib
from dataclasses import dataclass, field
from pathlib import Path

# Profile controls which optional artifacts are expected at all.
PROFILE_KEYS = {"wave": "trace", "coverage": "coverage"}


def sha256_file(path: Path) -> str | None:
    if not path.is_file():
        return None
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


@dataclass
class ArtifactRecord:
    kind: str
    path: str
    sha256: str | None = None
    bytes: int | None = None
    complete: bool = True
    expected: bool = False
    note: str = ""

    def as_dict(self) -> dict:
        return {
            "kind": self.kind, "path": self.path, "sha256": self.sha256,
            "bytes": self.bytes, "complete": self.complete,
            "expected": self.expected, "note": self.note,
        }


def register(kind: str, path: Path | str | None, *, expected: bool = False,
             note: str = "") -> ArtifactRecord:
    """Register one artifact, hashing it when it exists.

    A missing file is registered as incomplete with an explicit note instead of being
    dropped, so the document shows what the stage did not produce.
    """
    if path is None or str(path) == "":
        return ArtifactRecord(kind=kind, path="", sha256=None, bytes=None,
                              complete=False, expected=expected,
                              note=note or "not produced")
    resolved = Path(path)
    exists = resolved.is_file()
    return ArtifactRecord(
        kind=kind,
        path=str(resolved).replace("\\", "/"),
        sha256=sha256_file(resolved) if exists else None,
        bytes=resolved.stat().st_size if exists else None,
        complete=exists,
        expected=expected,
        note=note if exists else (note or "missing"),
    )


def expected_kinds(*, stage: str, profile: dict) -> set[str]:
    """Which artifacts this stage/profile must produce.

    The run log is always expected: every attempt that starts has a log. Waveform and
    coverage are profile-controlled and are only expected for an attempt that reached
    the run stage.
    """
    if stage in ("build", "elaboration", "cpp"):
        # A failed build never reaches simulation: the build log is the only evidence.
        return {"build_log"}
    kinds = {"run_log"}
    if profile.get(PROFILE_KEYS["wave"], False):
        kinds.add("wave")
    if profile.get(PROFILE_KEYS["coverage"], False):
        kinds.add("coverage")
    return kinds


@dataclass
class ArtifactVerdict:
    ok: bool
    reasons: list[str] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {"ok": self.ok, "reasons": list(self.reasons), "missing": list(self.missing)}


def judge(artifacts: list[ArtifactRecord], *, stage: str, profile: dict) -> ArtifactVerdict:
    """Artifact completeness judgement for one attempt."""
    reasons: list[str] = []
    missing: list[str] = []
    required = expected_kinds(stage=stage, profile=profile)
    by_kind = {item.kind: item for item in artifacts}
    for kind in sorted(required):
        record = by_kind.get(kind)
        if record is None or not record.complete:
            missing.append(kind)
            reasons.append(f"expected_artifact_missing={kind}")
    # Expected-but-unregistered artifacts are also a defect: the registry must reflect
    # the stage, otherwise a report cannot tell "not produced" from "not registered".
    for kind in required:
        record = by_kind.get(kind)
        if record is not None and not record.expected:
            reasons.append(f"artifact_not_flagged_expected={kind}")
    return ArtifactVerdict(ok=not reasons, reasons=reasons, missing=missing)


def verdict_with_uvm_errors(process_exit: int | None, error_ids: list[str],
                            fatal_ids: list[str], artifact_verdict: ArtifactVerdict) -> tuple[bool, list[str]]:
    """Combine process outcome, UVM outcome and artifact completeness.

    A zero exit code with UVM errors is a failure: the simulator is happy, the
    verification is not.
    """
    reasons: list[str] = []
    if process_exit != 0:
        reasons.append(f"process_exit={process_exit}")
    if error_ids:
        reasons.append(f"uvm_errors={error_ids}")
    if fatal_ids:
        reasons.append(f"uvm_fatals={fatal_ids}")
    reasons.extend(artifact_verdict.reasons)
    return (not reasons, reasons)
