"""SigFlow P4-05 -- reporting: normalised JSON, JUnit XML and projection rules.

Rules the reports must obey:

  * semantic fields only. Timestamps and UUIDs are not part of the comparison surface,
    so a report can be diffed between attempts without spurious differences;
  * execution state and coverage state are reported separately: "the tests ran" and
    "the bins were hit" are different questions;
  * paths handed to an agent are repository-relative or opaque ids, never absolute
    local paths;
  * a failure is normalised into (code, stage, signature) so the same defect produces
    the same signature across attempts, and a retry that flips a verdict is reported
    as flaky rather than silently green.
"""

from __future__ import annotations

import json
import re
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

_UUID_RE = re.compile(r"[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}")
_TIMESTAMP_RE = re.compile(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})")
_ATTEMPT_SUFFIX_RE = re.compile(r"\d{8}T\d{6}\.\d+Z-[0-9a-f]{8}")


def relative_path(path: str | None, repo: Path) -> str | None:
    """Project a path for an agent-facing report: repository-relative or opaque."""
    if not path:
        return None
    candidate = Path(path)
    try:
        return str(candidate.resolve().relative_to(repo)).replace("\\", "/")
    except (ValueError, OSError):
        return f"<external>/{candidate.name}"


def redact(text: str, repo: Path) -> str:
    """Remove absolute local paths, UUIDs and timestamps from free text."""
    if not text:
        return ""
    cleaned = str(text)
    # Both separators, because the same location is written both ways on Windows.
    for prefix in {str(repo), str(repo).replace("\\", "/")}:
        for suffix in ("/", "\\"):
            cleaned = cleaned.replace(prefix + suffix, "")
        cleaned = cleaned.replace(prefix, "")
    cleaned = _TIMESTAMP_RE.sub("<timestamp>", cleaned)
    cleaned = _UUID_RE.sub("<uuid>", cleaned)
    cleaned = _ATTEMPT_SUFFIX_RE.sub("<attempt>", cleaned)
    return cleaned


@dataclass
class FailureSignature:
    code: str
    stage: str
    signature: str

    def as_dict(self) -> dict:
        return {"code": self.code, "stage": self.stage, "signature": self.signature}


def signature_of(reasons: list[str], stage: str, code: str) -> FailureSignature:
    """A stable signature: the sorted reason tokens, without time or identity."""
    tokens = sorted({re.sub(r"\d+", "#", reason.strip()) for reason in reasons if reason.strip()})
    return FailureSignature(code=code, stage=stage, signature=";".join(tokens))


@dataclass
class CaseOutcome:
    case_id: str
    test_id: str
    seed: int | None
    state: str
    code: str = ""
    stage: str = "none"
    reasons: list[str] = field(default_factory=list)
    coverage: dict = field(default_factory=dict)
    evidence: str | None = None
    attempts: int = 1

    def signature(self) -> FailureSignature:
        return signature_of(self.reasons, self.stage, self.code)

    def as_dict(self, repo: Path) -> dict:
        return {
            "case_id": self.case_id,
            "test_id": self.test_id,
            "seed": self.seed,
            "state": self.state,
            "attempts": self.attempts,
            "flaky": self.state == "passed" and self.attempts > 1 and bool(self.code),
            "failure": self.signature().as_dict() if self.state not in ("passed",) else None,
            "coverage": self.coverage,
            "evidence": relative_path(self.evidence, repo),
        }


def classify_flaky(history: list[CaseOutcome]) -> list[CaseOutcome]:
    """Mark the outcomes of a cell whose earlier attempt failed and later passed."""
    if len(history) < 2:
        return history
    first, last = history[0], history[-1]
    if first.state != "passed" and last.state == "passed":
        last.attempts = len(history)
        last.code = first.code
        last.stage = first.stage
    return history


def to_json(outcomes: list[CaseOutcome], repo: Path, *, meta: dict | None = None) -> dict:
    """Normalised JSON report: execution state and coverage are separate sections."""
    cases = [outcome.as_dict(repo) for outcome in outcomes]
    execution = {
        "total": len(cases),
        "passed": sum(1 for case in cases if case["state"] == "passed"),
        "failed": sum(1 for case in cases if case["state"] == "failed"),
        "error": sum(1 for case in cases if case["state"] == "error"),
        "cancelled": sum(1 for case in cases if case["state"] == "cancelled"),
        "timeout": sum(1 for case in cases if case["state"] == "timeout"),
        "blocked": sum(1 for case in cases if case["state"] == "blocked"),
        "flaky": sum(1 for case in cases if case["flaky"]),
    }
    coverage = {
        case["case_id"] + "/" + case["test_id"]: case["coverage"]
        for case in cases if case["coverage"]
    }
    return {
        "schema": "sigflow.report.v1",
        "meta": {key: redact(str(value), repo) for key, value in (meta or {}).items()},
        "execution": execution,
        "coverage": coverage,
        "cases": cases,
    }


def to_junit(outcomes: list[CaseOutcome], *, suite_name: str = "sigflow.verification") -> str:
    """JUnit XML projection: only state and the normalised signature cross into XML."""
    suite = ET.Element("testsuite", {
        "name": suite_name,
        "tests": str(len(outcomes)),
        "failures": str(sum(1 for item in outcomes if item.state not in ("passed",))),
        "errors": "0",
        "skipped": str(sum(1 for item in outcomes if item.state in ("blocked", "cancelled"))),
    })
    for outcome in outcomes:
        case = ET.SubElement(suite, "testcase", {
            "classname": outcome.case_id,
            "name": f"{outcome.test_id}[seed={outcome.seed}]",
        })
        if outcome.state not in ("passed",):
            signature = outcome.signature()
            failure = ET.SubElement(case, "failure", {
                "type": signature.code or "verification_failure",
                "message": signature.signature[:400] or outcome.state,
            })
            failure.text = f"stage={outcome.stage}\nstate={outcome.state}"
        if outcome.coverage:
            ET.SubElement(case, "properties").append(
                ET.Element("property", {"name": "coverage", "value": json.dumps(outcome.coverage, sort_keys=True)}))
    return ET.tostring(suite, encoding="unicode")


def write_reports(outcomes: list[CaseOutcome], out_dir: Path, repo: Path,
                  *, meta: dict | None = None) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    document = to_json(outcomes, repo, meta=meta)
    json_path = out_dir / "report.json"
    json_path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    junit_path = out_dir / "junit.xml"
    junit_path.write_text(to_junit(outcomes), encoding="utf-8")
    return {"json": str(json_path).replace("\\", "/"),
            "junit": str(junit_path).replace("\\", "/"),
            "document": document}
