"""SigFlow P5-01 -- produce debug links from verification evidence.

A failure is only debuggable if four things line up: the obligation that was violated,
where it lives in the source, which instance/signal and simulation time it happened at,
and which region of the waveform shows it. This module derives those links from the
evidence the P3/P4 engine already writes (assertion registry lines, violation lines,
scoreboard summaries, run logs, attempt revision) and keeps them revision-bound.

Rules:

  * every field is either observed in a log or derived from observed fields; a guess is
    marked `inferred` and the report says so;
  * a link never crosses revisions: the record carries the attempt and project hash, and
    `merge` rejects links produced for another revision;
  * a tick always carries its unit, so a simulation time is never confused with an
    evaluation count.
"""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass, field
from pathlib import Path

SCHEMA = "sigflow.debug-link.v1"

REGISTRY_RE = re.compile(r"SF_ASSERT_REGISTRY assert_id=(?P<assert_id>\S+) req=(?P<req>\S+) "
                         r"kind=(?P<kind>\S+) instance=(?P<instance>\S+) source=(?P<source>\S+)"
                         r"(?: line=(?P<line>\d+))?")
VIOLATION_RE = re.compile(r"SF_ASSERT_VIOLATION assert_id=(?P<assert_id>\S+) req=(?P<req>\S+) "
                          r"instance=(?P<instance>\S+) time=(?P<time>\d+)")
SCOREBOARD_RE = re.compile(r"SF_SCOREBOARD scope=(?P<scope>\S+) matched=(?P<matched>\d+) "
                           r"mismatch=(?P<mismatch>\d+) missing=(?P<missing>\d+) "
                           r"duplicate=(?P<duplicate>\d+) unexpected=(?P<unexpected>\d+) "
                           r"reset=(?P<reset>\d+) timeout=(?P<timeout>\d+) pass=(?P<pass>\d+)")
FRAMING_RE = re.compile(r"SF_DIAG kind=uart_framing_error scope=(?P<scope>\S+) detail=(?P<detail>.*)")
# The scoreboard names the offending transaction on its own diagnostic line, so a
# mismatch link can carry a real transaction identity instead of only a count.
MISMATCH_RE = re.compile(r"SF_DIAG kind=mismatch scope=(?P<scope>\S+) "
                         r"detail=expected\[(?P<expected>.*?)\] observed\[(?P<observed>.*?)\]")
INSTANCE_RE = re.compile(r"SF_INSTANCE role=(?P<role>\S+) index=(?P<index>\d+) "
                         r"name=(?P<name>\S+) module=(?P<module>\S+)")
# A UVM scope carries the agent/scoreboard index, which the testbench pairs with a
# design instance index via SF_INSTANCE. Both spellings appear in the two instances.
AGENT_INDEX_RE = re.compile(r"(?:agent|sb)_(?P<index>\d+)")
UVM_ERROR_RE = re.compile(r"UVM_(?P<sev>FATAL|ERROR)\s+\S+\(\d+\)\s+@\s*(?P<time>\d+):\s*"
                          r"(?P<component>\S+)\s+\[(?P<id>[^\]]+)\]\s*(?P<message>.*)")
TIME_UNIT = "ps"  # the locked profile's UVM time unit for these runs


def _file_digest(relative: str, repo: Path) -> str | None:
    """Digest of the source file a link points at, so a stale source is visible."""
    if not relative:
        return None
    path = Path(relative)
    if not path.is_absolute():
        path = repo / relative
    if not path.is_file():
        return None
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()[:32]


def _short_hash(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest().upper()[:16].lower()


@dataclass
class DebugLink:
    failure_id: str
    kind: str
    revision: dict
    obligation: dict = field(default_factory=dict)
    design: dict = field(default_factory=dict)
    time: dict = field(default_factory=dict)
    uvm: dict = field(default_factory=dict)
    wave: dict = field(default_factory=dict)
    evidence: list[str] = field(default_factory=list)
    confidence: str = "observed"

    def as_dict(self) -> dict:
        return {
            "schema": SCHEMA,
            "failure_id": self.failure_id,
            "kind": self.kind,
            "revision": self.revision,
            "obligation": self.obligation,
            "design": self.design,
            "time": self.time,
            "uvm": self.uvm,
            "wave": self.wave,
            "evidence": list(self.evidence),
            "confidence": self.confidence,
        }


def _failure_id(case_id: str, attempt_id: str, kind: str, key: str) -> str:
    return "fail_" + _short_hash(f"{case_id}|{attempt_id}|{kind}|{key}")


def _revision_block(result: dict) -> dict:
    tool = result.get("tool", {})
    toolchain = result.get("toolchain", {})
    builds = result.get("builds") or [{}]
    sources = builds[0].get("sources_sha256", {}) if builds else {}
    digest = "&".join(f"{key}={value}" for key, value in sorted(sources.items()))
    design_digest = hashlib.sha256(digest.encode("utf-8")).hexdigest().upper() if digest else ""
    return {
        "case_id": result.get("case_id", ""),
        "attempt_id": result.get("attempt_id", ""),
        "project_sha256": result.get("project_sha256", ""),
        "toolchain_digest": toolchain.get("fingerprint_digest", ""),
        "design_sources_digest": design_digest,
    }


def links_from_result(result: dict, repo: Path) -> list[DebugLink]:
    """Derive debug links from one attempt document."""
    revision = _revision_block(result)
    links: list[DebugLink] = []
    for scenario in result.get("scenarios", []):
        log_path = scenario.get("run_log")
        text = ""
        if log_path and Path(log_path).is_file():
            text = Path(log_path).read_text(encoding="utf-8", errors="replace")
        evidence_rel = _relative(log_path, repo)
        wave_path = _relative(scenario.get("wave"), repo)
        wave_bytes = scenario.get("wave_bytes") or 0
        wave_block = {"path": wave_path, "format": "vcd" if wave_path and wave_path.endswith(".vcd") else None,
                      "begin": None, "end": None,
                      "complete": bool(wave_path) and wave_bytes > 0}

        # Design instances the testbench published, in index order. A UVM scope that
        # names agent_<n> is paired with the instance at that index, so an aggregate
        # scoreboard failure is attributed to the design instance it actually watched.
        instances = [(int(match.group("index")), match.group("name"), match.group("module"))
                     for match in INSTANCE_RE.finditer(text)]
        instances.sort()

        def instance_for_scope(scope: str) -> tuple[str, str, str]:
            match = AGENT_INDEX_RE.search(scope or "")
            if match:
                index = int(match.group("index"))
                for entry in instances:
                    if entry[0] == index:
                        return entry[1], entry[2], "derived"
            if len(instances) == 1:
                return instances[0][1], instances[0][2], "derived"
            return "", "", "inferred"

        # ---- assertion violations
        registry = {}
        for match in REGISTRY_RE.finditer(text):
            registry[match.group("assert_id")] = {
                "req": match.group("req"), "instance": match.group("instance"),
                "source": match.group("source"), "kind": match.group("kind"),
                "line": int(match.group("line")) if match.group("line") else 0,
            }
        for match in VIOLATION_RE.finditer(text):
            assert_id = match.group("assert_id")
            entry = registry.get(assert_id, {})
            tick = int(match.group("time"))
            link = DebugLink(
                failure_id=_failure_id(revision["case_id"], revision["attempt_id"],
                                       "sva_violation", assert_id),
                kind="sva_violation",
                revision=revision,
                obligation={"checker": assert_id, "req_id": entry.get("req", match.group("req")),
                            "source_file": entry.get("source", ""),
                            # 0 means the props author did not state a line; it is reported
                            # as unknown (null) rather than as line 0.
                            "source_line": (entry.get("line") or None),
                            "source_hash": _file_digest(entry.get("source", ""), repo)},
                design={"instance": entry.get("instance", match.group("instance")),
                        "signal": None, "module": None},
                time={"tick": tick, "unit": TIME_UNIT, "clock": "clk", "cycle_index": None},
                uvm={"component": entry.get("instance", match.group("instance")),
                     "sequence": None, "transaction_id": None, "transaction": None},
                wave={**wave_block, "begin": tick, "end": tick},
                evidence=[item for item in (evidence_rel,) if item],
                confidence="observed",
            )
            links.append(link)

        # ---- per-transaction mismatches: the identity behind the aggregate counts
        mismatches = [match.groupdict() for match in MISMATCH_RE.finditer(text)]
        first_mismatch = mismatches[0] if mismatches else None

        # ---- scoreboard mismatch / missing
        for match in SCOREBOARD_RE.finditer(text):
            mismatch = int(match.group("mismatch"))
            missing = int(match.group("missing"))
            duplicate = int(match.group("duplicate"))
            for kind, count in (("scoreboard_mismatch", mismatch),
                                ("scoreboard_missing", missing)):
                if count <= 0:
                    continue
                link = DebugLink(
                    failure_id=_failure_id(revision["case_id"], revision["attempt_id"], kind,
                                           f"{match.group('scope')}:{count}"),
                    kind=kind,
                    revision=revision,
                    obligation={"checker": match.group("scope"), "req_id": "",
                                "source_file": "", "source_line": None, "source_hash": None},
                    design={"instance": (instance_for_scope(match.group("scope"))[0]
                                         or _instance_from_scope(match.group("scope"))),
                            "signal": None,
                            "module": instance_for_scope(match.group("scope"))[1] or None},
                    time={"tick": None, "unit": TIME_UNIT, "clock": None, "cycle_index": None},
                    uvm={"component": match.group("scope"), "sequence": None,
                         "transaction_id": (_transaction_id(first_mismatch)
                                            if (kind == "scoreboard_mismatch" and first_mismatch)
                                            else None),
                         "transaction": (_transaction_text(first_mismatch, count)
                                         if (kind == "scoreboard_mismatch" and first_mismatch)
                                         else f"count={count} matched={match.group('matched')}")},
                    wave={**wave_block},
                    evidence=[item for item in (evidence_rel,) if item],
                    confidence="observed",
                )
                links.append(link)

        # ---- framing diagnostics
        for match in FRAMING_RE.finditer(text):
            link = DebugLink(
                failure_id=_failure_id(revision["case_id"], revision["attempt_id"],
                                       "framing_error", match.group("scope")),
                kind="framing_error",
                revision=revision,
                obligation={"checker": match.group("scope"), "req_id": "", "source_file": "",
                            "source_line": None, "source_hash": None},
                design={"instance": (instance_for_scope(match.group("scope"))[0]
                                     or _instance_from_scope(match.group("scope"))),
                        "signal": None,
                        "module": instance_for_scope(match.group("scope"))[1] or None},
                time={"tick": None, "unit": TIME_UNIT, "clock": None, "cycle_index": None},
                uvm={"component": match.group("scope"), "sequence": None,
                     "transaction_id": None, "transaction": match.group("detail").strip()},
                wave={**wave_block},
                evidence=[item for item in (evidence_rel,) if item],
                confidence="observed",
            )
            links.append(link)

        # ---- UVM fatal / error with a timestamp
        for match in UVM_ERROR_RE.finditer(text):
            tick = int(match.group("time"))
            kind = "uvm_fatal" if match.group("sev") == "FATAL" else "scoreboard_mismatch"
            link = DebugLink(
                failure_id=_failure_id(revision["case_id"], revision["attempt_id"], kind,
                                       f"{match.group('id')}:{tick}"),
                kind=kind,
                revision=revision,
                obligation={"checker": match.group("id"), "req_id": "", "source_file": "",
                            "source_line": None, "source_hash": None},
                design={"instance": (instance_for_scope(match.group("component"))[0]
                                     or _instance_from_scope(match.group("component"))),
                        "signal": None,
                        "module": instance_for_scope(match.group("component"))[1] or None},
                time={"tick": tick, "unit": TIME_UNIT, "clock": None, "cycle_index": None},
                uvm={"component": match.group("component"), "sequence": None,
                     "transaction_id": None, "transaction": match.group("message").strip()[:200]},
                wave={**wave_block, "begin": tick, "end": tick},
                evidence=[item for item in (evidence_rel,) if item],
                confidence="observed",
            )
            links.append(link)

        # ---- a failing scenario with no parsed signature still gets a link, marked inferred
        if scenario.get("status") != "PASS" and not any(
                link.uvm.get("component", "").startswith(scenario.get("id", "\0")) for link in links):
            if not links or scenario.get("reasons"):
                link = DebugLink(
                    failure_id=_failure_id(revision["case_id"], revision["attempt_id"],
                                           "timeout" if scenario.get("timed_out") else "build_failure",
                                           scenario.get("id", "")),
                    kind="timeout" if scenario.get("timed_out") else "build_failure",
                    revision=revision,
                    obligation={"checker": scenario.get("id", ""), "req_id": "",
                                "source_file": "", "source_line": None, "source_hash": None},
                    design={"instance": "", "signal": None, "module": None},
                    time={"tick": None, "unit": TIME_UNIT, "clock": None, "cycle_index": None},
                    uvm={"component": None, "sequence": None, "transaction_id": None,
                         "transaction": "; ".join(scenario.get("reasons", []))[:200]},
                    wave={**wave_block},
                    evidence=[item for item in (evidence_rel,) if item],
                    confidence="inferred",
                )
                links.append(link)

    return _fold_duplicates(links)


def _fold_duplicates(links: list[DebugLink]) -> list[DebugLink]:
    """Fold the UVM error line into the scoreboard summary it duplicates.

    A failing scoreboard emits both a summary line (counts, no timestamp) and a
    UVM_ERROR line (timestamp, internal id). They describe one failure, so the tick is
    copied onto the summary link and the duplicate is dropped instead of being reported
    as a second, unrelated failure.
    """
    summaries = {link.uvm.get("component"): link for link in links
                 if link.kind == "scoreboard_mismatch"
                 and link.obligation.get("checker", "").startswith("uvm_")}
    folded: list[DebugLink] = []
    for link in links:
        component = link.uvm.get("component") or ""
        is_internal = link.obligation.get("checker") in ("SF_SCOREBOARD", "SF_CHECK", "SF_CONFIG", "SF_VIF", "SF_AGENT")
        if is_internal and component in summaries:
            target = summaries[component]
            if target.time.get("tick") is None and link.time.get("tick") is not None:
                target.time = dict(link.time)
                target.wave = {**target.wave, "begin": link.time["tick"], "end": link.time["tick"]}
            target.evidence = sorted({*target.evidence, *link.evidence})
            continue
        folded.append(link)
    # de-duplicate by failure id, keeping the first (most specific) observation
    seen: dict[str, DebugLink] = {}
    for link in folded:
        seen.setdefault(link.failure_id, link)
    return list(seen.values())


def _relative(path: str | None, repo: Path) -> str | None:
    if not path:
        return None
    candidate = Path(path)
    try:
        return str(candidate.resolve().relative_to(repo)).replace("\\", "/")
    except (ValueError, OSError):
        return f"<external>/{candidate.name}"


def _transaction_id(mismatch: dict | None) -> str | None:
    if not mismatch:
        return None
    return "txn_" + _short_hash(f"{mismatch['expected']}|{mismatch['observed']}")


def _transaction_text(mismatch: dict | None, count: int) -> str:
    if not mismatch:
        return f"count={count}"
    return (f"expected[{mismatch['expected']}] observed[{mismatch['observed']}] "
            f"(first of {count})")


def _instance_from_scope(scope: str) -> str:
    """The design instance a UVM scope belongs to, when the scope names one."""
    for part in re.split(r"[.:]", scope):
        if part.startswith("dut"):
            return part
    return ""


def merge(links: list[dict], *, expected_revision: dict) -> tuple[list[dict], list[str]]:
    """Merge links from several attempts, refusing cross-revision contamination.

    A link produced for another revision is dropped with a reason, never silently
    applied to this one: that is what keeps a stale attempt from painting the current
    waveform.
    """
    kept: list[dict] = []
    rejected: list[str] = []
    for link in links:
        revision = link.get("revision", {})
        for key in ("attempt_id", "project_sha256"):
            expected = expected_revision.get(key)
            if expected and revision.get(key) and revision[key] != expected:
                rejected.append(f"{link.get('failure_id')}: {key} {revision[key]} != {expected}")
                break
        else:
            kept.append(link)
    return kept, rejected


def write_links(links: list[DebugLink], out_path: Path) -> dict:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    document = {
        "schema": "sigflow.debug-links.v1",
        "count": len(links),
        "links": [link.as_dict() for link in links],
    }
    out_path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return {"path": str(out_path).replace("\\", "/"), "document": document}
