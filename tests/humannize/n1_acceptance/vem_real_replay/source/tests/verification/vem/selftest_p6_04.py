#!/usr/bin/env python3
"""P6-04 self-test: the controlled loop and its audit trail.

Acceptance criteria:

  1. the whole loop reproduces: analysis -> proposal -> validation -> isolated run ->
     analysis, with every step in a hash-chained journal;
  2. every stop condition is explicit: budget, forbidden action, invalidated evidence,
     no proposal, or the defect being detected;
  3. the loop never silently rewrites the RTL or a historical result: digests of the
     design sources and the project documents are identical before and after;
  4. the journal is tamper-evident: editing a record breaks the chain on reload.
"""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent            # tests/verification
REPO = ROOT.parent.parent
sys.path.insert(0, str(ROOT))

from vem.audit import AgentLoop, AuditJournal  # noqa: E402
from vem.propose import Proposer  # noqa: E402
from vem.store import VemStore  # noqa: E402
from vem.tools import Vem  # noqa: E402

PROJECT_ROOT = ROOT / "project"
ARTIFACTS = PROJECT_ROOT / ".artifacts"


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def digests(paths: list[Path]) -> dict[str, str]:
    out = {}
    for path in paths:
        if path.is_file():
            out[str(path)] = hashlib.sha256(path.read_bytes()).hexdigest()
    return out


def main() -> int:
    print("P6-04 agent loop self-test")

    # ---- 1. the journal is tamper-evident on its own
    journal = AuditJournal()
    journal.append("a", {"x": 1})
    journal.append("b", {"y": 2})
    ok, problems = journal.verify()
    check(ok and not problems, "a fresh journal verifies")
    journal.entries[1].payload["y"] = 99
    ok, problems = journal.verify()
    check(not ok and problems, "an edited record breaks the chain")

    # ---- 2. stop conditions that need no simulator
    case_ids = sorted(path.name.replace(".verification.json", "")
                      for path in (PROJECT_ROOT / "projects").glob("*.verification.json"))
    case = "full_adder" if "full_adder" in case_ids else (case_ids[0] if case_ids else "")
    if not case:
        print("  SKIP: no project documents")
        return 0
    project = json.loads((PROJECT_ROOT / "projects" / f"{case}.verification.json")
                         .read_text(encoding="utf-8"))
    vem = Vem(PROJECT_ROOT, ARTIFACTS)
    vem.open_session("tok", role="ui", capabilities={
        "read:projects", "read:tests", "read:runs", "read:logs", "read:wave",
        "read:coverage", "read:problems"})
    store = VemStore(PROJECT_ROOT, ARTIFACTS)

    # The loop analyses what the latest attempt actually ran, so the scenario must come
    # from that attempt rather than from the project's full test list.
    expectations = {item["id"]: item.get("expect", "pass") for item in project.get("tests", [])}
    attempt = store.latest_attempt(case)
    recorded = [item.get("id") for item in attempt.scenarios()]
    defect_test = next((item for item in recorded if expectations.get(item, "pass") != "pass"), None)
    if defect_test is None:
        defect_test = next((item for item in recorded
                            if "defect" in item or "inject" in item), None)
    if defect_test is None:
        print(f"  SKIP: the latest {case} attempt has no defect scenario ({recorded})")
        return 0
    loop = AgentLoop(vem, store, Proposer())

    work = Path(tempfile.mkdtemp(prefix="p6-04-"))

    # evidence invalidated by a code change: the loop refuses to reason over stale citations
    result = loop.run(case, defect_test, work / "mutated", runs=1,
                      mutation="rtl changed by an operator")
    check(result.stop_reason == "evidence", f"a code mutation stops the loop ({result.stop_reason})")
    check("modified" in result.detail, "the stop detail says why")
    check(result.runs == [], "no run was spent on invalidated evidence")

    # zero budget: the loop stops before spending a run
    result = loop.run(case, defect_test, work / "no_budget", runs=0)
    check(result.stop_reason in ("budget", "detected", "no_proposal"),
          f"a zero budget stops the loop explicitly ({result.stop_reason})")
    if result.stop_reason == "budget":
        check(result.runs == [], "a zero budget spends no run")

    # ---- 3. the real loop, with the design and the project documents watched
    design = [REPO / item for item in project.get("design", {}).get("sources", [])]
    project_files = sorted((PROJECT_ROOT / "projects").glob("*.json"))
    before = digests(design + project_files)
    result = loop.run(case, defect_test, work / "loop", runs=1)
    after = digests(design + project_files)
    print(f"       loop: stop={result.stop_reason} steps={result.steps} "
          f"runs={len(result.runs)} detail={result.detail[:80]}")
    check(result.stop_reason in ("detected", "budget", "no_proposal", "forbidden"),
          f"the loop stopped with an explicit reason ({result.stop_reason})")
    check(before == after,
          "no design source or project document changed during the loop")
    chain_ok, problems = result.journal.verify()
    check(chain_ok, f"the loop journal verifies ({problems[:1]})")
    steps = [entry.step for entry in result.journal.entries]
    for required in ("start", "analysis", "proposal", "run"):
        if result.stop_reason == "no_proposal" and required == "run":
            continue
        check(required in steps, f"the journal records the '{required}' step")

    # ---- 4. the record survives a round trip and stays verifiable
    path = result.journal.write(work / "loop" / "journal.jsonl")
    reloaded = AuditJournal.load(path)
    ok, problems = reloaded.verify()
    check(ok and len(reloaded.entries) == len(result.journal.entries),
          "the journal reloads and still verifies")
    document = result.as_dict()
    check(document["journal_verified"] is True, "the loop report states the chain is verified")
    check(document["stop_reason"] == result.stop_reason, "the report keeps the stop reason")
    json.dumps(document)

    print(f"  work dir: {str(work).replace(chr(92), '/')}")
    print("P6-04 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
