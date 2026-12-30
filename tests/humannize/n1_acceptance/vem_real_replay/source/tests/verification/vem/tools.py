"""SigFlow P6-01 -- the VEM tool surface an agent may call.

Every tool is a plain function over the store, returning JSON-ready dictionaries. Three
rules hold for all of them:

  * authorization first: a call needs a valid agent token plus either a live grant or a
    capability the token already carries; an agent token may never issue a grant;
  * references are revision-bound and completeness-flagged (the store guarantees both);
  * a fabricated or out-of-range reference is refused with a code, and the refusal is
    recorded as an unknown so the agent cannot mistake refusal for absence.

No tool runs a shell, opens a GUI, or writes into a project without a proposal path.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

from .model import (
    EVIDENCE_KINDS,
    Grant,
    Hypothesis,
    Problem,
    Revision,
    Unknown,
    VemError,
    short_hash,
)
from .store import VemStore


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


@dataclass
class Session:
    """An agent session: token, project scope, grants and the tools it may use."""

    token: str
    role: str = "agent"                     # agent | ui
    project_id: str = ""
    capabilities: set[str] = field(default_factory=set)
    grants: dict[str, Grant] = field(default_factory=dict)
    unknowns: list[Unknown] = field(default_factory=list)
    refusals: list[dict] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {"role": self.role, "project_id": self.project_id,
                "capabilities": sorted(self.capabilities),
                "grants": [grant.as_dict() for grant in self.grants.values()],
                "unknowns": [item.as_dict() for item in self.unknowns],
                "refusals": list(self.refusals)}


class Vem:
    """The VEM facade: authorization, tools and problem assembly."""

    TOOL_CAPABILITY = {
        "list_projects": "read:projects",
        "list_tests": "read:tests",
        "get_run": "read:runs",
        "get_log_slice": "read:logs",
        "get_wave_slice": "read:wave",
        "get_coverage": "read:coverage",
        "list_problems": "read:problems",
        "get_problem": "read:problems",
    }

    def __init__(self, project_root: Path, artifacts_root: Path):
        self.store = VemStore(project_root, artifacts_root)
        self.sessions: dict[str, Session] = {}

    # -- authorization -----------------------------------------------------
    def open_session(self, token: str, *, role: str = "agent", project_id: str = "",
                     capabilities: set[str] | None = None) -> Session:
        if role not in ("agent", "ui"):
            raise VemError("bad_role", f"unknown role: {role}")
        session = Session(token=token, role=role, project_id=project_id,
                          capabilities=set(capabilities or ()))
        self.sessions[token] = session
        return session

    def issue_grant(self, token: str, *, project_id: str, capabilities: list[str],
                    single_use: bool = False, ttl_s: int = 3600) -> Grant:
        """Only the UI token may issue grants, exactly like the product gateway."""
        session = self.sessions.get(token)
        if session is None:
            raise VemError("bad_token", "unknown token")
        if session.role != "ui":
            refusal = {"tool": "issue_grant", "code": "forbidden_issuer",
                       "detail": "an agent token may not issue grants"}
            session.refusals.append(refusal)
            raise VemError("forbidden_issuer", refusal["detail"])
        grant = Grant(grant_id="grant_" + short_hash(project_id + "&".join(sorted(capabilities))
                                                     + str(len(session.grants))),
                      project_id=project_id, capabilities=list(capabilities),
                      issued_by="ui", single_use=single_use,
                      expires_at=str(int(datetime.now(timezone.utc).timestamp()) + ttl_s))
        session.grants[grant.grant_id] = grant
        return grant

    def _authorize(self, session: Session, tool: str, project_id: str) -> None:
        needed = self.TOOL_CAPABILITY.get(tool)
        if needed is None:
            raise VemError("unknown_tool", f"no such tool: {tool}")
        if session.project_id and project_id and session.project_id != project_id:
            session.refusals.append({"tool": tool, "code": "out_of_scope", "detail": project_id})
            raise VemError("out_of_scope", f"session is scoped to {session.project_id}")
        have = set(session.capabilities)
        for grant in session.grants.values():
            if grant.project_id == project_id and (not grant.single_use or not grant.used):
                have.update(grant.capabilities)
        if needed not in have:
            session.refusals.append({"tool": tool, "code": "missing_capability",
                                     "detail": needed})
            raise VemError("missing_capability", f"{tool} needs {needed}",
                           detail={"have": sorted(have)})
        for grant in session.grants.values():
            if grant.single_use and needed in grant.capabilities and grant.project_id == project_id:
                grant.used = True

    def _record_refusal(self, session: Session, tool: str, error: VemError) -> None:
        session.refusals.append({"tool": tool, "code": error.code, "detail": error.detail})
        if error.code in ("unknown_signal", "no_wave", "unknown_log", "unknown_attempt",
                          "unknown_scenario", "unknown_coverage_group", "unknown_project"):
            session.unknowns.append(Unknown(
                question=f"{tool} could not resolve the requested reference: {error.message}",
                domain="reference", severity="medium",
                probes=[f"list the valid references for {tool}"]))

    def call(self, token: str, tool: str, arguments: dict | None = None) -> dict:
        """One tool call. Errors are values, not exceptions, for an agent to inspect."""
        session = self.sessions.get(token)
        if session is None:
            return {"ok": False, "error": VemError("bad_token", "unknown token").as_dict()}
        arguments = arguments or {}
        project_id = arguments.get("project") or session.project_id
        try:
            self._authorize(session, tool, project_id)
            handler = getattr(self, f"_tool_{tool}")
            payload = handler(session, arguments)
            return {"ok": True, "tool": tool, "result": payload}
        except VemError as error:
            self._record_refusal(session, tool, error)
            return {"ok": False, "tool": tool, "error": error.as_dict()}

    # -- tools -------------------------------------------------------------
    def _tool_list_projects(self, session: Session, arguments: dict) -> dict:
        projects = self.store.projects()
        return {"projects": [{"case_id": case_id,
                              "title": document.get("title", ""),
                              "tests": len(document.get("tests", []))}
                             for case_id, document in projects.items()]}

    def _tool_list_tests(self, session: Session, arguments: dict) -> dict:
        case_id = arguments["project"]
        return {"project": case_id, "tests": self.store.tests(case_id)}

    def _tool_get_run(self, session: Session, arguments: dict) -> dict:
        case_id = arguments["project"]
        attempt = (self.store.attempt(case_id, arguments["attempt"])
                   if arguments.get("attempt") else self.store.latest_attempt(case_id))
        scenarios = []
        for scenario in attempt.scenarios():
            scenarios.append({
                "test_id": scenario.get("id"),
                "state": "passed" if scenario.get("status") == "PASS" else "failed",
                "expect": scenario.get("expect", "pass"),
                "reasons": scenario.get("reasons", []),
                "stage": scenario.get("stage", "none"),
                "coverage": scenario.get("coverage", []),
            })
        return {"case_id": case_id, "attempt_id": attempt.attempt_id,
                "revision": attempt.revision.as_dict(),
                "verdict": attempt.document.get("verdict", ""),
                "scenarios": scenarios,
                "cache_hit": bool(((attempt.document.get("builds") or [{}])[0]
                                   .get("cache") or {}).get("hit", False))}

    def _tool_get_log_slice(self, session: Session, arguments: dict) -> dict:
        evidence = self.store.log_evidence(
            arguments["project"], arguments["attempt"], arguments["scenario"],
            arguments["pattern"], context=int(arguments.get("context", 2)))
        lines = self.store.log_lines(arguments["project"], arguments["attempt"],
                                     arguments["scenario"])
        begin = evidence.locator["begin_line"]
        end = evidence.locator["end_line"]
        return {"evidence": evidence.as_dict(),
                "lines": lines[begin - 1:end]}

    def _tool_get_wave_slice(self, session: Session, arguments: dict) -> dict:
        evidence, transitions = self.store.wave_slice(
            arguments["project"], arguments["attempt"], arguments["scenario"],
            arguments["signal"], int(arguments["t_begin"]), int(arguments["t_end"]))
        return {"evidence": evidence.as_dict(), "transitions": transitions}

    def _tool_get_coverage(self, session: Session, arguments: dict) -> dict:
        evidence = self.store.coverage_evidence(
            arguments["project"], arguments["attempt"], arguments["scenario"],
            arguments.get("group"))
        return {"evidence": evidence.as_dict()}

    # -- problems ----------------------------------------------------------
    def collect_problems(self, case_id: str) -> list[Problem]:
        """Turn failed scenarios, coverage gaps and detected defects into problems.

        Each problem quotes only evidence the store can resolve, and every missing
        piece of context becomes an unknown rather than an assumption.
        """
        attempt = self.store.latest_attempt(case_id)
        revision = attempt.revision
        problems: list[Problem] = []
        for scenario in attempt.scenarios():
            test_id = scenario.get("id", "")
            state = "passed" if scenario.get("status") == "PASS" else "failed"
            expect = scenario.get("expect", "pass")
            if state == "failed" and expect == "pass":
                kind = "failing_test"
            elif state == "passed" and expect != "pass":
                kind = "defect_detected"
            else:
                continue
            evidence: list = []
            unknowns: list = []
            try:
                evidence.append(self.store.log_evidence(case_id, attempt.attempt_id,
                                                        test_id, r"SF_SCOREBOARD|SF_ASSERT_VIOLATION"))
            except VemError:
                unknowns.append(Unknown(question=f"no checker lines found for {test_id}",
                                        domain="evidence", probes=["inspect the run log"]))
            if scenario.get("wave"):
                evidence.append(self.store.coverage_evidence(case_id, attempt.attempt_id, test_id)
                                if False else self.store.log_evidence(
                                    case_id, attempt.attempt_id, test_id, r"."))
            problems.append(Problem(
                problem_id="prob_" + short_hash(f"{case_id}|{attempt.attempt_id}|{test_id}|{kind}"),
                title=f"{test_id}: {kind.replace('_', ' ')}",
                kind=kind, revision=revision,
                severity="high" if kind == "failing_test" else "medium",
                evidence=evidence, unknowns=unknowns,
                context={"case_id": case_id, "test_id": test_id, "expect": expect,
                         "reasons": scenario.get("reasons", [])}))
        # coverage gaps are problems too, even when every test passed
        for scenario in attempt.scenarios():
            groups = scenario.get("coverage", []) or []
            weak = [item for item in groups if float(item.get("coverage", 100.0)) < 100.0]
            if not weak:
                continue
            problems.append(Problem(
                problem_id="prob_" + short_hash(f"{case_id}|{attempt.attempt_id}|coverage|{scenario.get('id')}"),
                title=f"{scenario.get('id')}: coverage gap ({len(weak)} group(s) below 100%)",
                kind="coverage_gap", revision=revision, severity="low",
                evidence=[self.store.coverage_evidence(case_id, attempt.attempt_id,
                                                       scenario.get("id", ""))],
                context={"case_id": case_id, "groups": weak}))
        return problems

    def _tool_list_problems(self, session: Session, arguments: dict) -> dict:
        problems = self.collect_problems(arguments["project"])
        return {"problems": [{"problem_id": item.problem_id, "title": item.title,
                              "kind": item.kind, "severity": item.severity,
                              "evidence": len(item.evidence),
                              "unknowns": len(item.unknowns)}
                             for item in problems]}

    def _tool_get_problem(self, session: Session, arguments: dict) -> dict:
        problems = {item.problem_id: item for item in self.collect_problems(arguments["project"])}
        problem = problems.get(arguments["problem_id"])
        if problem is None:
            raise VemError("unknown_problem", f"no problem {arguments['problem_id']}",
                           detail={"known": sorted(problems)})
        return {"problem": problem.as_dict()}
