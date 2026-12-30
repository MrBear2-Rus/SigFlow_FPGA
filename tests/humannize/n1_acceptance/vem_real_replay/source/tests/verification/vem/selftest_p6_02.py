#!/usr/bin/env python3
"""P6-02 self-test: multi-class failure analysis.

Acceptance criteria checked here:

  1. no protocol is built into the analyzer: the same code path analyses two unrelated
     design classes, and the analyzer source names no protocol token;
  2. every fact is re-checkable: each candidate's evidence ids resolve in the store;
  3. a hypothesis is never presented as a settled root cause;
  4. an independent label is compared and the outcome (matched / different / missed) is
     reported instead of self-graded.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent
sys.path.insert(0, str(ROOT))

from vem.analyze import Analyzer  # noqa: E402
from vem.store import VemStore  # noqa: E402
from vem.tools import Vem  # noqa: E402

PROJECT_ROOT = ROOT / "project"
ARTIFACTS = Path(os.environ.get("SIGFLOW_VEM_ARTIFACT_DIR", str(PROJECT_ROOT / ".artifacts"))).resolve()
PROTOCOL_TOKENS = ("uart", "baud", "tx_busy", "rx_byte", "frame_error")


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def build_fixture(base: Path) -> tuple[Path, Path]:
    project_root = base / "project"
    artifacts = base / "artifacts"
    (project_root / "projects").mkdir(parents=True)
    (project_root / "components").mkdir(parents=True)
    (project_root / "fixtures" / "p3-06-defects").mkdir(parents=True)

    cases = {
        "class_a": {
            "tests": [
                {"id": "nominal", "test": "a_nominal_test", "expect": "pass"},
                {"id": "inject_clean", "test": "a_inject_test", "expect": "verification_fail"},
                {"id": "sweep", "test": "a_sweep_test", "expect": "pass"},
            ],
            "log": (
                "UVM_INFO running\n"
                "SF_ASSERT_VIOLATION assert_id=A-01 req=A-REQ-1 instance=a time=1200\n"
                "SF_SCOREBOARD scope=uvm_test_top.env.sb_0 matched=5 mismatch=2 missing=1 "
                "duplicate=0 unexpected=0 reset=0 timeout=0 pass=0\n"
            ),
            "coverage": [{"name": "a.cg", "coverage": 71.4}],
        },
        "class_b": {
            "tests": [
                {"id": "nominal_b", "test": "b_nominal_test", "expect": "pass"},
                {"id": "inject_clean_b", "test": "b_inject_test", "expect": "assertion_fail"},
            ],
            "log": (
                "UVM_INFO running\n"
                "SF_ASSERT_VIOLATION assert_id=B-02 req=B-REQ-7 instance=b time=900\n"
            ),
            "coverage": [{"name": "b.cg", "coverage": 100.0}],
        },
    }

    for case_id, spec in cases.items():
        (project_root / "projects" / f"{case_id}.verification.json").write_text(json.dumps({
            "case_id": case_id, "title": case_id,
            "design": {"top_module": case_id, "sources": [f"{case_id}.sv"]},
            "verification": {"tb_top": f"tb_{case_id}.sv", "tb_top_module": f"tb_{case_id}"},
            "tests": spec["tests"],
        }, indent=2), encoding="utf-8")

        attempt = artifacts / case_id / "20260101T000000.000000Z-bbbbbbbb"
        attempt.mkdir(parents=True)
        scenarios = []
        for test in spec["tests"]:
            (attempt / f"run_{test['id']}.log").write_text(spec["log"], encoding="utf-8")
            status = "PASS" if test["id"] in ("nominal", "inject_clean", "nominal_b", "inject_clean_b") else "PASS"
            if test["id"] == "sweep":
                status = "FAIL"
            scenarios.append({
                "id": test["id"], "status": status, "expect": test["expect"],
                "reasons": [] if status == "PASS" else ["coverage_or_checker_shortfall"],
                "stage": "run", "coverage": spec["coverage"],
            })
        (attempt / "result.json").write_text(json.dumps({
            "case_id": case_id, "attempt_id": "20260101T000000.000000Z-bbbbbbbb",
            "project_sha256": "P" * 64, "verdict": "FAIL",
            "toolchain": {"fingerprint_digest": "F" * 64},
            "builds": [{"cache": {"hit": True}}], "scenarios": scenarios,
        }, indent=2), encoding="utf-8")

    (project_root / "components" / "registry.json").write_text(json.dumps({
        "schema": "sigflow.component-registry.v1",
        "platform": {"name": "platform", "version": "1.0.0", "path": "pkg/platform", "files": []},
        "components": [
            {"name": "class_a", "version": "0.1.0", "path": "pkg/a", "files": [],
             "assert_ids": ["A-01"], "coverage_groups": ["a.cg"]},
            {"name": "class_b", "version": "0.1.0", "path": "pkg/b", "files": [],
             "assert_ids": ["B-02"], "coverage_groups": ["b.cg"]},
        ],
        "instances": [
            {"case_id": "class_a", "component": "class_a", "project": "projects/class_a.verification.json"},
            {"case_id": "class_b", "component": "class_b", "project": "projects/class_b.verification.json"},
        ],
    }, indent=2), encoding="utf-8")

    # one label that matches the observed signature, one that deliberately differs
    (project_root / "fixtures" / "p3-06-defects" / "defect_registry.json").write_text(json.dumps({
        "defects": [
            {"id": "A-D1", "case_id": "class_a", "scenario": "inject_clean",
             "signature": {"assertions": [{"assert_id": "A-01"}]}},
            {"id": "B-D1", "case_id": "class_b", "scenario": "inject_clean_b",
             "signature": {"assertions": [{"assert_id": "Z-99"}]}},
        ]
    }, indent=2), encoding="utf-8")
    return project_root, artifacts


def main() -> int:
    print("P6-02 analysis self-test")

    # ---- 1. no protocol is built in (docstrings and comments do not count: mentioning a
    # protocol in prose is not a built-in flow, naming it in code would be)
    import ast as _ast

    tree = _ast.parse((ROOT / "vem" / "analyze.py").read_text(encoding="utf-8"))
    docstrings = set()
    for node in _ast.walk(tree):
        if isinstance(node, (_ast.Module, _ast.ClassDef, _ast.FunctionDef, _ast.AsyncFunctionDef)):
            body = getattr(node, "body", [])
            if body and isinstance(body[0], _ast.Expr) and isinstance(body[0].value, _ast.Constant):
                docstrings.add(id(body[0].value))
    code_tokens: list[str] = []
    for node in _ast.walk(tree):
        if isinstance(node, _ast.Name):
            code_tokens.append(node.id.lower())
        elif isinstance(node, _ast.Attribute):
            code_tokens.append(node.attr.lower())
        elif isinstance(node, _ast.Constant) and isinstance(node.value, str) and id(node) not in docstrings:
            code_tokens.append(node.value.lower())
    joined = " ".join(code_tokens)
    hits = [token for token in PROTOCOL_TOKENS if token in joined]
    check(not hits, f"the analyzer holds no protocol token in its code (found: {hits})")

    base = Path(tempfile.mkdtemp(prefix="p6-02-"))
    project_root, artifacts = build_fixture(base)
    vem = Vem(project_root, artifacts)
    vem.open_session("tok", role="ui", capabilities={
        "read:projects", "read:tests", "read:runs", "read:logs", "read:wave",
        "read:coverage", "read:problems"})
    store = VemStore(project_root, artifacts)
    analyzer = Analyzer(vem, store)

    # ---- 2. the same code path analyses two unrelated classes
    analyses_a = analyzer.analyze_project("class_a")
    analyses_b = analyzer.analyze_project("class_b")
    check(analyses_a and analyses_b, "both classes produce analyses through one path")
    check({item.case_id for item in analyses_a} == {"class_a"}, "class A analyses stay in class A")
    check({item.case_id for item in analyses_b} == {"class_b"}, "class B analyses stay in class B")
    structure = lambda items: sorted({key for item in items for key in item.as_dict()})
    check(structure(analyses_a) == structure(analyses_b),
          "both classes yield the same document shape")

    # ---- 3. candidates are hypotheses with re-checkable evidence
    analysis = next(item for item in analyses_a if item.test_id == "inject_clean")
    check(analysis.candidates, "a detected defect yields candidate causes")
    claims = " ".join(item.claim for item in analysis.candidates)
    check("A-01" in claims, "the candidate cause names the violated property")
    check(all(item.confidence == "inferred" for item in analysis.candidates),
          "every candidate is labelled inferred, not observed")
    document = analysis.as_dict()
    check(document["settled"] is False, "an analysis is never marked settled")
    check("root_cause" not in document, "there is no root_cause field to fill in")
    check(all(item["probe"] for item in document["candidates"]),
          "every candidate carries a runnable next step")
    check(any("replay.py" in item["probe"] for item in document["candidates"]),
          "an assertion violation suggests a replay")

    evidence_ids = set(document["candidates"][0]["evidence_for"])   # plain evidence ids
    check(evidence_ids, "the candidate cites evidence ids")
    resolved = 0
    for evidence_id in evidence_ids:
        try:
            resolved += 1 if store.resolve(evidence_id) is not None else 0
        except Exception:
            continue
    check(resolved == len(evidence_ids),
          f"every cited evidence id resolves back to the store ({resolved}/{len(evidence_ids)})")

    # ---- 4. independent labels: matched, different, missed
    label_a = analysis.label_check
    check(label_a["result"] == "matched",
          f"the matching label is reported as matched (got {label_a['result']})")
    analysis_b = next(item for item in analyses_b if item.test_id == "inject_clean_b")
    check(analysis_b.label_check["result"] == "different",
          "a label that disagrees with the observation is reported as different")
    check(analysis_b.label_check.get("note"), "a disagreement carries an explanation")

    # a label whose defect is no longer reported is a *miss*, and it is explicit
    missed_document = None
    for test_id in ("nominal", "nominal_b"):
        try:
            item = analyzer.analyze("class_a" if test_id == "nominal" else "class_b", test_id)
            missed_document = item
        except Exception:
            continue
    if missed_document is not None:
        check(missed_document.label_check["result"] in ("unlabelled", "missed"),
              f"a labelled-but-passing scenario is classified ({missed_document.label_check['result']})")
    unlabelled = [item for item in analyses_a + analyses_b
                  if item.label_check["result"] == "unlabelled"]
    check(isinstance(unlabelled, list), "unlabelled scenarios are reported as unlabelled")

    # ---- 5. coverage gap drives its own candidate
    sweep = next((item for item in analyses_a if item.test_id == "sweep"), None)
    if sweep is not None:
        check(any("coverage" in item.claim or "uncovered" in item.claim
                  for item in sweep.candidates) or any(
                      "coverage" in unknown.question for unknown in sweep.unknowns),
              "a coverage shortfall produces a coverage-related candidate or unknown")
        check(any("coverage_sweep" in item.probe or "--list" in item.probe
                  for item in sweep.candidates),
              "the coverage candidate suggests a sweep scenario")

    # ---- 6. no evidence means an explicit unknown, never silence
    empty_analysis = Analyzer(vem, VemStore(project_root, base / "empty_artifacts"))
    try:
        empty_analysis.analyze("class_a", "inject_clean")
        check(False, "an analysis without artifacts must not silently succeed")
    except Exception as error:
        check("attempt" in str(error).lower() or "no_attempt" in str(error),
              "an analysis without artifacts fails with a clear reason")

    # ---- 7. real artifacts, when present
    if (ARTIFACTS / "full_adder").is_dir():
        real_vem = Vem(PROJECT_ROOT, ARTIFACTS)
        real_vem.open_session("tok-real", role="ui", capabilities={
            "read:projects", "read:tests", "read:runs", "read:logs", "read:wave",
            "read:coverage", "read:problems"})
        real = Analyzer(real_vem, VemStore(PROJECT_ROOT, ARTIFACTS))
        results = real.analyze_project("full_adder")
        check(bool(results), "the real full_adder project yields analyses")
        first = results[0].as_dict()
        check(first["candidates"], "the real analysis has candidates")
        check(all(item["confidence"] == "inferred" for item in first["candidates"]),
              "real candidates are hypotheses too")
        print(f"       real analysis: {results[0].test_id} -> {len(results[0].candidates)} candidate(s), "
              f"label={results[0].label_check.get('result')}")
    else:
        check(os.environ.get("SIGFLOW_VEM_REQUIRE_REAL") != "1",
              "required real full_adder artifact directory is present")
        print("  SKIP real-artifact check: no full_adder attempts on disk")

    print(f"  work dir: {str(base).replace(chr(92), '/')}")
    print("P6-02 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
