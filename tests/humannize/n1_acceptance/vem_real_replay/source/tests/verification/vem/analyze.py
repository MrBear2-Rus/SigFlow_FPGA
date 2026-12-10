"""SigFlow P6-02 -- failure analysis over the VEM, for any design class.

The analyzer answers "why is this failing, and what should I try next?" without knowing
anything about a particular protocol: every candidate cause is derived from the failure
evidence and from the component/project metadata (assert ids, requirement prefixes,
coverage groups, scenario expectations). UART-specific hints would be a bug, and the
self-test asserts their absence.

Discipline:

  * candidate causes are `Hypothesis` records, never conclusions: a cause is settled only
    by a test that fails or passes for a stated reason;
  * every claim points at evidence ids from the VEM, so each fact is re-checkable;
  * a next step is a concrete, runnable suggestion (a scenario or a command line), not
    "investigate further";
  * when an independent label exists (the defect registry's expected signature for an
    injected fault), it is compared and the result is reported as matched / different /
    missed -- the analyzer never grades itself.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path

from .model import Hypothesis, Problem, Unknown, VemError, short_hash
from .store import VemStore
from .tools import Vem

SIGNATURE_PATTERNS = {
    "assert_id": re.compile(r"SF_ASSERT_VIOLATION assert_id=(?P<value>\S+)"),
    "framing": re.compile(r"SF_DIAG kind=(?P<value>\w+)"),
    "uvm_error": re.compile(r"UVM_ERROR .*\[(?P<value>[^\]]+)\]"),
}


@dataclass
class Candidate:
    """One candidate cause with the evidence behind it and a next step."""

    claim: str
    evidence_ids: list[str] = field(default_factory=list)
    contradicting: list[str] = field(default_factory=list)
    probe: str = ""
    confidence: str = "inferred"     # never "observed": a cause is not an observation

    def as_hypothesis(self) -> Hypothesis:
        return Hypothesis(claim=self.claim, evidence_for=list(self.evidence_ids),
                          evidence_against=list(self.contradicting), probe=self.probe,
                          status="testing")

    def as_dict(self) -> dict:
        return {"claim": self.claim, "evidence_for": list(self.evidence_ids),
                "evidence_against": list(self.contradicting), "probe": self.probe,
                "confidence": self.confidence}


@dataclass
class Analysis:
    problem_id: str
    case_id: str
    test_id: str
    candidates: list[Candidate] = field(default_factory=list)
    unknowns: list[Unknown] = field(default_factory=list)
    signature: dict = field(default_factory=dict)
    label_check: dict = field(default_factory=dict)

    def as_dict(self) -> dict:
        return {
            "schema": "sigflow.analysis.v1",
            "problem_id": self.problem_id,
            "case_id": self.case_id,
            "test_id": self.test_id,
            "signature": dict(self.signature),
            "candidates": [item.as_dict() for item in self.candidates],
            "unknowns": [item.as_dict() for item in self.unknowns],
            "label_check": dict(self.label_check),
            # There is no "root_cause" field on purpose: only a test can settle a cause.
            "settled": False,
        }


def _scoreboard_of(lines: list[str]) -> dict:
    counts: dict[str, int] = {}
    for line in lines:
        match = re.search(r"SF_SCOREBOARD scope=(\S+)", line)
        if not match:
            continue
        for key in ("matched", "mismatch", "missing", "duplicate", "unexpected", "timeout"):
            found = re.search(rf"{key}=(\d+)", line)
            if found:
                counts[key] = counts.get(key, 0) + int(found.group(1))
    return counts


def _assertions_of(lines: list[str]) -> list[dict]:
    hits = []
    for line in lines:
        match = re.search(r"SF_ASSERT_VIOLATION assert_id=(?P<id>\S+) req=(?P<req>\S+) "
                          r"instance=(?P<instance>\S+) time=(?P<time>\d+)", line)
        if match:
            hits.append({"assert_id": match.group("id"), "req": match.group("req"),
                         "instance": match.group("instance"), "time": int(match.group("time"))})
    return hits


class Analyzer:
    def __init__(self, vem: Vem, store: VemStore):
        self.vem = vem
        self.store = store

    # -- context -----------------------------------------------------------
    def _component_of(self, case_id: str) -> dict:
        registry_path = self.store.project_root / "components" / "registry.json"
        if not registry_path.is_file():
            return {}
        registry = json.loads(registry_path.read_text(encoding="utf-8"))
        for entry in registry.get("instances", []):
            if entry.get("case_id") != case_id:
                continue
            for component in registry.get("components", []):
                if component.get("name") == entry.get("component"):
                    return {"instance": entry, "component": component}
        return {}

    def _defect_label(self, case_id: str, test_id: str) -> dict:
        """The independent label for an injected fault, when the registry has one.

        The registry keys entries by design class (`uart`, `full_adder`) while the runtime
        keys by case id (`uart_link`, `full_adder`), so the match accepts either: a case
        whose id starts with the class name belongs to that class.
        """
        path = self.store.project_root / "fixtures" / "p3-06-defects" / "defect_registry.json"
        if not path.is_file():
            return {}
        document = json.loads(path.read_text(encoding="utf-8"))
        entries = document.get("defects", []) if isinstance(document, dict) else []
        for entry in entries:
            if entry.get("scenario") != test_id:
                continue
            design_class = entry.get("design_class") or ""
            entry_case = entry.get("case_id") or ""
            if (entry_case and entry_case == case_id) or \
               (design_class and case_id.startswith(design_class)):
                return entry
        return {}

    # ---- label signatures are human descriptions, so they are parsed into checks
    def _label_tokens(self, signature) -> list[dict]:
        if isinstance(signature, dict):
            return []
        tokens: list[dict] = []
        for raw in str(signature).split(","):
            item = raw.strip()
            if not item:
                continue
            lowered = item.lower()
            if lowered.endswith("absent"):
                tokens.append({"kind": "absent", "value": item.rsplit(None, 1)[0].strip()})
            elif "mismatch>=" in lowered:
                tokens.append({"kind": "at_least_mismatch",
                               "value": int(item.split(">=")[1])})
            elif "mismatch=" in lowered:
                tokens.append({"kind": "mismatch", "value": int(item.split("=")[-1])})
            elif "assert_id=" in lowered:
                tokens.append({"kind": "contains",
                               "value": item[item.lower().index("assert_id="):]})
            elif "sf_diag" in lowered:
                tokens.append({"kind": "contains", "value": item})
            elif "sf_scoreboard" in lowered and "=" in item:
                tokens.append({"kind": "contains", "value": "pass=" + item.split("pass=")[-1]})
            elif "=" in item:
                name, _, value = item.partition("=")
                tokens.append({"kind": "counter", "name": name.strip(), "value": int(value.strip())}
                              if value.strip().isdigit() else {"kind": "contains", "value": item})
            else:
                tokens.append({"kind": "unparsed", "value": item})
        return tokens

    def _label_matches(self, label: dict, log_lines: list[str], board: dict,
                       observed: dict | None = None) -> dict:
        signature = label.get("expected_signature") or label.get("signature")
        tokens = self._label_tokens(signature) if signature else []
        if not tokens and isinstance(signature, dict):
            flat_expected = dict(self._flatten(signature))
            flat_observed = dict(self._flatten(observed or {}))
            if flat_expected:
                return {"result": "matched" if all(flat_observed.get(k) == v
                                                  for k, v in flat_expected.items()) else "different",
                        "checks": []}
            return {"result": "unlabelled", "checks": []}
        if not tokens:
            return {"result": "unlabelled", "checks": []}
        text = "\n".join(log_lines)
        checks: list[dict] = []
        unparsed = 0
        for token in tokens:
            kind = token["kind"]
            if kind == "unparsed":
                unparsed += 1
                checks.append({"token": token["value"], "ok": None, "why": "unparsed token"})
            elif kind == "absent":
                ok = token["value"] not in text
                checks.append({"token": token["value"], "ok": ok,
                               "why": "must be absent" if ok else "still present"})
            elif kind == "contains":
                ok = token["value"] in text
                checks.append({"token": token["value"], "ok": ok,
                               "why": "found" if ok else "not found"})
            elif kind == "mismatch":
                ok = board.get("mismatch", 0) == token["value"]
                checks.append({"token": f"mismatch={token['value']}", "ok": ok,
                               "why": f"observed mismatch={board.get('mismatch', 0)}"})
            elif kind == "at_least_mismatch":
                ok = board.get("mismatch", 0) >= token["value"]
                checks.append({"token": f"mismatch>={token['value']}", "ok": ok,
                               "why": f"observed mismatch={board.get('mismatch', 0)}"})
            elif kind == "counter":
                ok = token["name"] in text and f"{token['name']}={token['value']}" in text
                checks.append({"token": f"{token['name']}={token['value']}", "ok": ok,
                               "why": "counter line found" if ok else "counter line absent"})
        decided = [item for item in checks if item["ok"] is not None]
        failed = [item for item in decided if not item["ok"]]
        if not decided:
            result = "unlabelled"
        elif not failed:
            result = "partial" if unparsed else "matched"
        else:
            result = "different"
        return {"result": result, "checks": checks, "unparsed": unparsed}

    @staticmethod
    def _flatten(value, prefix=""):
        if isinstance(value, dict):
            for key, item in value.items():
                yield from Analyzer._flatten(item, f"{prefix}{key}.")
        elif isinstance(value, (list, tuple)):
            for index, item in enumerate(value):
                yield from Analyzer._flatten(item, f"{prefix}{index}.")
        else:
            yield prefix.rstrip("."), value

    # -- analysis ----------------------------------------------------------
    def analyze(self, case_id: str, test_id: str, attempt_id: str | None = None) -> Analysis:
        project = self.store.project(case_id)
        attempt = (self.store.attempt(case_id, attempt_id) if attempt_id
                   else self.store.latest_attempt(case_id))
        scenario = attempt.scenario(test_id)
        if not scenario:
            raise VemError("unknown_scenario", f"no scenario {test_id} in the latest attempt")
        try:
            log_lines = self.store.log_lines(case_id, attempt.attempt_id, test_id)
        except VemError:
            log_lines = []

        analysis = Analysis(
            problem_id="prob_" + short_hash(f"{case_id}|{attempt.attempt_id}|{test_id}"),
            case_id=case_id, test_id=test_id)

        board = _scoreboard_of(log_lines)
        assertions = _assertions_of(log_lines)
        coverage = scenario.get("coverage", []) or []
        weak_groups = [item for item in coverage if float(item.get("coverage", 100.0)) < 100.0]

        evidence_ids: list[str] = []
        if log_lines:
            try:
                evidence = self.store.log_evidence(case_id, attempt.attempt_id, test_id,
                                                   r"SF_ASSERT_VIOLATION|SF_SCOREBOARD|SF_DIAG")
                evidence_ids.append(evidence.evidence_id)
            except VemError:
                pass
        if weak_groups:
            try:
                evidence_ids.append(self.store.coverage_evidence(
                    case_id, attempt.attempt_id, test_id).evidence_id)
            except VemError:
                pass

        analysis.signature = {
            "scoreboard": board,
            "assertions": assertions,
            "weak_coverage_groups": [item.get("name") for item in weak_groups],
            "stage": scenario.get("stage", "none"),
            "reasons": scenario.get("reasons", []),
        }

        # ---- candidate causes, each with a concrete next step
        for violation in assertions:
            analysis.candidates.append(Candidate(
                claim=(f"the registered property {violation['assert_id']} "
                       f"({violation['req']}) does not hold at t={violation['time']}"),
                evidence_ids=list(evidence_ids),
                probe=self._replay_probe(case_id, test_id, attempt.attempt_id),
                confidence="inferred"))
        if board.get("mismatch"):
            analysis.candidates.append(Candidate(
                claim=(f"the reference model and the design disagree on at least one "
                       f"transaction (mismatch={board['mismatch']})"),
                evidence_ids=list(evidence_ids),
                probe=self._seed_probe(case_id, test_id),
                confidence="inferred"))
        if board.get("missing"):
            analysis.candidates.append(Candidate(
                claim=(f"transactions are dropped: {board['missing']} expected observation(s) "
                       f"never arrived"),
                evidence_ids=list(evidence_ids),
                probe=self._scenario_probe(case_id, ["inject_missing", "missing"]),
                confidence="inferred"))
        if weak_groups:
            names = ", ".join(str(item.get("name")) for item in weak_groups)
            analysis.candidates.append(Candidate(
                claim=f"stimulus does not reach the uncovered bins of {names}",
                evidence_ids=list(evidence_ids),
                probe=self._scenario_probe(case_id, ["coverage_sweep", "sweep"]),
                confidence="inferred"))
        if scenario.get("stage") in ("build", "elaboration", "cpp"):
            analysis.candidates.append(Candidate(
                claim=(f"the attempt stopped in the {scenario['stage']} stage, so no simulation "
                       f"result exists to explain"),
                evidence_ids=list(evidence_ids),
                probe=f"inspect the build log of attempt {attempt.attempt_id}",
                confidence="inferred"))

        if not analysis.candidates:
            analysis.unknowns.append(Unknown(
                question=f"the failure of {test_id} has no recognised signature",
                domain="analysis", severity="high",
                probes=["inspect the run log manually", "check the scenario expectation"],
                evidence_ids=list(evidence_ids)))
        if not evidence_ids:
            analysis.unknowns.append(Unknown(
                question=f"no resolvable evidence for {test_id}",
                domain="evidence", severity="high",
                probes=["re-run the scenario to produce logs"]))

        # ---- independent label comparison
        # The registry states, in prose, the evidence a detected defect leaves behind.
        # Each token is checked against this run: a label whose evidence is entirely
        # absent is a *miss*, one that partly matches is *different*.
        label = self._defect_label(case_id, test_id)
        if label:
            comparison = self._label_matches(label, log_lines, board, analysis.signature)
            result = comparison["result"]
            decided = [item for item in comparison.get("checks", []) if item["ok"] is not None]
            if result == "different" and decided and not any(item["ok"] for item in decided):
                result = "missed"
            analysis.label_check = {
                "label_id": label.get("id") or label.get("defect_id") or "",
                "expected": label.get("expected_signature"),
                "observed": analysis.signature,
                "result": result,
                "checks": comparison.get("checks", []),
                "note": ("" if result == "matched" else
                         ("some label tokens could not be parsed" if result == "partial" else
                          ("the registered evidence left no trace in this run" if result == "missed"
                           else "the observed evidence does not match the registered label"))),
            }
            if result == "missed":
                analysis.unknowns.append(Unknown(
                    question=(f"{label.get('id') or 'the registered defect'} is registered for "
                              f"{test_id} but left no evidence in this run"),
                    domain="label", severity="high",
                    probes=["re-run the scenario", "check that the mutant is still applied"],
                    evidence_ids=list(evidence_ids)))
        else:
            analysis.label_check = {"result": "unlabelled",
                                    "note": "no independent label for this scenario"}

        # the component's declared metadata makes the analysis comparable across classes
        component = self._component_of(case_id)
        if component:
            analysis.signature["component"] = {
                "name": component["component"].get("name"),
                "assert_ids": component["component"].get("assert_ids", []),
                "coverage_groups": component["component"].get("coverage_groups", []),
            }
        elif not analysis.unknowns:
            analysis.unknowns.append(Unknown(
                question=f"{case_id} is not registered in the component registry",
                domain="metadata", severity="low",
                probes=["add the instance to components/registry.json"]))
        return analysis

    @staticmethod
    def _signature_matches(expected: dict, observed: dict) -> bool:
        if not expected:
            return False

        def flatten(value, prefix=""):
            if isinstance(value, dict):
                for key, item in value.items():
                    yield from flatten(item, f"{prefix}{key}.")
            elif isinstance(value, (list, tuple)):
                # A label may describe a subset of a list (for example the violated
                # assertion id), so list elements are flattened with their index.
                for index, item in enumerate(value):
                    yield from flatten(item, f"{prefix}{index}.")
            else:
                yield prefix.rstrip("."), value

        expected_flat = dict(flatten(expected))
        observed_flat = dict(flatten(observed))
        return all(observed_flat.get(key) == value for key, value in expected_flat.items())

    # -- probes: runnable next steps --------------------------------------
    def _replay_probe(self, case_id: str, test_id: str, attempt_id: str) -> str:
        return (f"python tests/verification/project/runner/replay.py --attempt "
                f"tests/verification/project/.artifacts/{case_id}/{attempt_id} "
                f"--scenario {test_id}")

    def _seed_probe(self, case_id: str, test_id: str) -> str:
        return (f"python tests/verification/project/runner/run_project.py --project {case_id} "
                f"--test {test_id} --seed 101")

    def _scenario_probe(self, case_id: str, preferences: list[str]) -> str:
        tests = [item["test_id"] for item in self.store.tests(case_id)]
        for wanted in preferences:
            for test_id in tests:
                if wanted in test_id:
                    return (f"python tests/verification/project/runner/run_project.py "
                            f"--project {case_id} --test {test_id}")
        return f"python tests/verification/project/runner/run_project.py --project {case_id} --list"

    # -- batch -------------------------------------------------------------
    def analyze_project(self, case_id: str) -> list[Analysis]:
        analyses: list[Analysis] = []
        attempt = self.store.latest_attempt(case_id)
        for scenario in attempt.scenarios():
            test_id = scenario.get("id", "")
            state = "passed" if scenario.get("status") == "PASS" else "failed"
            expect = scenario.get("expect", "pass")
            if (state == "failed" and expect == "pass") or (state == "passed" and expect != "pass"):
                analyses.append(self.analyze(case_id, test_id))
        return analyses
