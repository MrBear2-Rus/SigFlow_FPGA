"""SigFlow P6-01 -- lazy artifact store behind the VEM.

The store owns the only place that knows how verification artifacts are laid out. It
loads lazily: listing a project or a test reads small JSON documents, and a run log or
waveform is only touched when an agent asks for a slice of it. Every resolution is
revision-bound and reports completeness, so a reference can never be quoted without
saying which attempt it came from and whether it was truncated.

Nothing here shells out. A request for a file the store does not know is refused with an
explicit code instead of being guessed at.
"""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass, field
from pathlib import Path

from .model import Evidence, Revision, VemError, short_hash

RUN_LOG_RE = re.compile(r"^run_(?P<scenario>[A-Za-z0-9_.-]+)\.log$")
VCD_RE = re.compile(r"^(?P<stem>.+)\.vcd$")


def _read_json(path: Path) -> dict:
    if not path.is_file():
        return {}
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def _digest_file(path: Path, limit: int = 1 << 20) -> str | None:
    if not path.is_file():
        return None
    digest = hashlib.sha256()
    read = 0
    with path.open("rb") as stream:
        while read < limit:
            chunk = stream.read(min(1 << 16, limit - read))
            if not chunk:
                break
            digest.update(chunk)
            read += len(chunk)
    return digest.hexdigest().upper()


@dataclass
class Attempt:
    case_id: str
    attempt_id: str
    directory: Path
    document: dict = field(default_factory=dict)

    @property
    def revision(self) -> Revision:
        toolchain = self.document.get("toolchain", {})
        return Revision(case_id=self.case_id, attempt_id=self.attempt_id,
                        project_sha256=self.document.get("project_sha256", ""),
                        toolchain_digest=toolchain.get("fingerprint_digest", ""))

    def scenarios(self) -> list[dict]:
        return self.document.get("scenarios", []) or []

    def scenario(self, scenario_id: str) -> dict:
        for item in self.scenarios():
            if item.get("id") == scenario_id:
                return item
        return {}


class VemStore:
    """Lazy, revision-checked access to a project's verification artifacts."""

    def __init__(self, project_root: Path, artifacts_root: Path):
        self.project_root = project_root
        self.artifacts_root = artifacts_root
        self._projects: dict[str, dict] | None = None
        self._attempts: dict[str, list[Attempt]] = {}
        self._logs: dict[tuple[str, str], list[str]] = {}
        # Every evidence record this store produced, so a cited id can be resolved back
        # to the observation it names ("all facts are re-checkable").
        self.evidence_index: dict[str, Evidence] = {}

    # -- projects / tests (small documents, loaded once) --------------------
    def projects(self) -> dict[str, dict]:
        if self._projects is None:
            projects: dict[str, dict] = {}
            for path in sorted((self.project_root / "projects").glob("*.verification.json")):
                document = _read_json(path)
                if not document.get("case_id"):
                    continue
                document["_path"] = str(path)
                projects[document["case_id"]] = document
            self._projects = projects
        return self._projects

    def project(self, case_id: str) -> dict:
        projects = self.projects()
        if case_id not in projects:
            raise VemError("unknown_project", f"no such project: {case_id}",
                           detail={"known": sorted(projects)})
        return projects[case_id]

    def tests(self, case_id: str) -> list[dict]:
        project = self.project(case_id)
        return [
            {
                "test_id": item["id"],
                "uvm_test": item.get("test", ""),
                "expect": item.get("expect", "pass"),
                "mutant": item.get("mutant"),
                "markers": item.get("markers", []),
                "absent_markers": item.get("absent_markers", []),
            }
            for item in project.get("tests", [])
        ]

    # -- attempts ----------------------------------------------------------
    def attempts(self, case_id: str) -> list[Attempt]:
        if case_id not in self._attempts:
            case_dir = self.artifacts_root / case_id
            attempts: list[Attempt] = []
            if case_dir.is_dir():
                for directory in sorted(item for item in case_dir.iterdir() if item.is_dir()):
                    document = _read_json(directory / "result.json")
                    if not document:
                        continue
                    attempts.append(Attempt(case_id=case_id,
                                            attempt_id=document.get("attempt_id", directory.name),
                                            directory=directory, document=document))
            self._attempts[case_id] = attempts
        return self._attempts[case_id]

    def latest_attempt(self, case_id: str) -> Attempt:
        attempts = self.attempts(case_id)
        if not attempts:
            raise VemError("no_attempt", f"no attempt recorded for {case_id}")
        return attempts[-1]

    def attempt(self, case_id: str, attempt_id: str) -> Attempt:
        for item in self.attempts(case_id):
            if item.attempt_id == attempt_id:
                return item
        raise VemError("unknown_attempt", f"no attempt {attempt_id} for {case_id}",
                       detail={"known": [item.attempt_id for item in self.attempts(case_id)]})

    def _register(self, evidence: Evidence) -> Evidence:
        self.evidence_index[evidence.evidence_id] = evidence
        return evidence

    def resolve(self, evidence_id: str) -> Evidence:
        """Look an evidence id up; an unknown id is refused, never approximated."""
        evidence = self.evidence_index.get(evidence_id)
        if evidence is None:
            raise VemError("unknown_evidence", f"no evidence with id {evidence_id}",
                           detail={"known": sorted(self.evidence_index)[:20]})
        return evidence

    # -- evidence: log slices ---------------------------------------------
    def log_lines(self, case_id: str, attempt_id: str, scenario_id: str) -> list[str]:
        key = (case_id, f"{attempt_id}|{scenario_id}")
        if key in self._logs:
            return self._logs[key]
        attempt = self.attempt(case_id, attempt_id)
        path = attempt.directory / f"run_{scenario_id}.log"
        if not path.is_file():
            raise VemError("unknown_log", f"no run log for scenario {scenario_id}",
                           detail={"attempt": attempt_id})
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        self._logs[key] = lines
        return lines

    def log_evidence(self, case_id: str, attempt_id: str, scenario_id: str,
                     pattern: str, *, context: int = 0, max_matches: int = 20) -> Evidence:
        """Evidence for the first matching lines of a run log."""
        lines = self.log_lines(case_id, attempt_id, scenario_id)
        matcher = re.compile(pattern)
        hits = [index for index, line in enumerate(lines) if matcher.search(line)]
        if not hits:
            raise VemError("no_match", f"pattern not found in {scenario_id} log: {pattern}",
                           detail={"lines": len(lines)})
        first, last = hits[0], hits[-1]
        begin = max(0, first - context)
        end = min(len(lines) - 1, last + context)
        attempt = self.attempt(case_id, attempt_id)
        path = attempt.directory / f"run_{scenario_id}.log"
        return self._register(Evidence(
            kind="log_lines", revision=attempt.revision, path=str(path).replace("\\", "/"),
            locator={"begin_line": begin + 1, "end_line": end + 1,
                     "matches": len(hits), "truncated": len(hits) > max_matches},
            complete=len(hits) <= max_matches,
            digest=_digest_file(path),
            extra={"pattern": pattern, "first_match": lines[first][:200]},
        ))

    # -- evidence: waveform slices ----------------------------------------
    def wave_path(self, case_id: str, attempt_id: str, scenario_id: str) -> Path:
        attempt = self.attempt(case_id, attempt_id)
        scenario = attempt.scenario(scenario_id)
        raw = scenario.get("wave")
        if raw:
            path = Path(raw)
            if path.is_file():
                return path
        candidate = attempt.directory / f"wave_{scenario_id}.vcd"
        if candidate.is_file():
            return candidate
        raise VemError("no_wave", f"no waveform recorded for {scenario_id}",
                       detail={"attempt": attempt_id})

    def wave_slice(self, case_id: str, attempt_id: str, scenario_id: str, signal: str,
                   t_begin: int, t_end: int) -> tuple[Evidence, list[dict]]:
        """Transitions of one signal in [t_begin, t_end] (inclusive), parsed lazily."""
        if t_end < t_begin:
            raise VemError("bad_range", f"t_end {t_end} precedes t_begin {t_begin}")
        path = self.wave_path(case_id, attempt_id, scenario_id)
        signals, changes, timescale = _parse_vcd(path)
        if signal not in signals:
            raise VemError("unknown_signal", f"signal not in waveform: {signal}",
                           detail={"known": sorted(signals)[:20]})
        transitions = [item for item in changes.get(signal, [])
                       if t_begin <= item["t"] <= t_end]
        attempt = self.attempt(case_id, attempt_id)
        evidence = Evidence(
            kind="wave_slice", revision=attempt.revision,
            path=str(path).replace("\\", "/"),
            locator={"signal": signal, "t_begin": t_begin, "t_end": t_end,
                     "timescale": timescale, "transitions": len(transitions)},
            complete=True, digest=_digest_file(path),
        )
        return self._register(evidence), transitions

    # -- evidence: coverage ------------------------------------------------
    def coverage(self, case_id: str, attempt_id: str, scenario_id: str) -> list[dict]:
        attempt = self.attempt(case_id, attempt_id)
        scenario = attempt.scenario(scenario_id)
        if not scenario:
            raise VemError("unknown_scenario", f"no scenario {scenario_id} in {attempt_id}")
        return scenario.get("coverage", []) or []

    def coverage_evidence(self, case_id: str, attempt_id: str, scenario_id: str,
                          group: str | None = None) -> Evidence:
        groups = self.coverage(case_id, attempt_id, scenario_id)
        if group is not None:
            groups = [item for item in groups if item.get("name") == group]
            if not groups:
                raise VemError("unknown_coverage_group", f"no covergroup {group}")
        attempt = self.attempt(case_id, attempt_id)
        return self._register(Evidence(
            kind="coverage_group", revision=attempt.revision,
            path=str((attempt.directory / "result.json")).replace("\\", "/"),
            locator={"scenario": scenario_id,
                     "groups": [item.get("name") for item in groups],
                     "weakest": min((item.get("coverage", 0.0) for item in groups), default=0.0)},
            complete=bool(groups), extra={"groups": groups},
        ))


# ---------------------------------------------------------------------------
# a deliberately small VCD reader: the VEM only needs value/transition slices, and the
# product's own backend is C++
# ---------------------------------------------------------------------------
def _parse_vcd(path: Path) -> tuple[dict[str, str], dict[str, list[dict]], str]:
    signals: dict[str, str] = {}          # name -> vcd id
    changes: dict[str, list[dict]] = {}
    timescale = ""
    current_time = 0
    started = False
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line:
            continue
        if not started:
            if line.startswith("$timescale"):
                timescale = line.replace("$timescale", "").replace("$end", "").strip()
            elif line.startswith("$var"):
                parts = line.split()
                if len(parts) >= 5:
                    name = parts[4]
                    identifier = parts[3]
                    signals[name] = identifier
                    changes.setdefault(name, [])
            elif line.startswith("$enddefinitions"):
                started = True
            continue
        if line.startswith("#"):
            current_time = int(line[1:])
            continue
        if line[0] in "01xzXZ":
            identifier, value = line[1:], line[0]
        elif line[0] in "bB":
            parts = line.split()
            if len(parts) < 2:
                continue
            value, identifier = parts[0][1:], parts[1]
        else:
            continue
        for name, vcd_id in signals.items():
            if vcd_id == identifier:
                changes[name].append({"t": current_time, "v": value})
                break
    return signals, changes, timescale
