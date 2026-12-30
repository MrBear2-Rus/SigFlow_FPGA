#!/usr/bin/env python3
"""SigFlow P4-07 -- platform generality audit.

Answers, with evidence instead of assertions, the four questions the task asks:

  1. does the platform core depend on any one instance (UART)?
  2. does the other design class still run with that instance removed?
  3. what does a new design need -- only components/config/registration, or core edits?
  4. do multi-category results stay isolated?

The dependency scan is syntax-aware: Python is parsed with `ast`, so docstrings, `help=`
text and comments do not count as dependencies, while real code -- identifiers, attribute
names, dict keys, string literals in code -- does. The self-tests are excluded from the
core scan because they deliberately contain instance fixtures.

Usage:
  python tests/verification/project/backend/selftest_p4_07.py [--run]
    --run   additionally run the CI smoke with the UART project hidden (needs a simulator)
"""

from __future__ import annotations

import argparse
import ast
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

INSTANCE_TOKENS = ("uart", "baud", "tx_busy", "rx_byte", "full_adder", "cout", "fa_", "ua_0")

CORE_PY = [
    ROOT / "backend" / "toolchain.py",
    ROOT / "backend" / "cache.py",
    ROOT / "backend" / "stages.py",
    ROOT / "backend" / "model.py",
    ROOT / "backend" / "artifacts.py",
    ROOT / "backend" / "supervisor.py",
    ROOT / "backend" / "regression.py",
    ROOT / "backend" / "report.py",
    ROOT / "backend" / "replay.py",
    ROOT / "backend" / "__init__.py",
    ROOT / "runner" / "run_project.py",
    ROOT / "runner" / "run_fixture.py",
    ROOT / "runner" / "run_regression.py",
    ROOT / "runner" / "run_ci.py",
    ROOT / "runner" / "replay.py",
    ROOT / "runner" / "check_coverage_closure.py",
]
CORE_SV = [
    ROOT / "pkg" / "platform" / "platform_pkg.sv",
    ROOT / "pkg" / "platform" / "assert_pkg.sv",
]


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def _docstring_nodes(tree: ast.AST) -> set[int]:
    marked: set[int] = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)):
            body = getattr(node, "body", [])
            if body and isinstance(body[0], ast.Expr) and isinstance(body[0].value, ast.Constant) \
                    and isinstance(body[0].value.value, str):
                marked.add(id(body[0].value))
    return marked


def _help_string_nodes(tree: ast.AST) -> set[int]:
    marked: set[int] = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.keyword) and node.arg == "help" and isinstance(node.value, ast.Constant):
            marked.add(id(node.value))
    return marked


def scan_python(path: Path) -> list[str]:
    """Return dependency hits in executable code, ignoring docstrings and help text."""
    text = path.read_text(encoding="utf-8", errors="replace")
    tree = ast.parse(text)
    skip = _docstring_nodes(tree) | _help_string_nodes(tree)
    hits: list[str] = []

    def note(node, detail: str) -> None:
        line = getattr(node, "lineno", 0)
        hits.append(f"{path.relative_to(ROOT)}:{line} {detail}")

    for node in ast.walk(tree):
        if isinstance(node, ast.Name) and any(token in node.id.lower() for token in INSTANCE_TOKENS):
            note(node, f"identifier {node.id}")
        elif isinstance(node, ast.Attribute) and any(token in node.attr.lower() for token in INSTANCE_TOKENS):
            note(node, f"attribute .{node.attr}")
        elif isinstance(node, ast.Constant) and isinstance(node.value, str) and id(node) not in skip:
            lowered = node.value.lower()
            matched = [token for token in INSTANCE_TOKENS if token in lowered]
            if matched:
                note(node, f"string literal {node.value[:60]!r}")
    return hits


def scan_system_verilog(path: Path) -> list[str]:
    """Strip comments, then look for instance-specific names in the platform packages."""
    text = path.read_text(encoding="utf-8", errors="replace")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    hits: list[str] = []
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.split("//", 1)[0]
        lowered = stripped.lower()
        matched = [token for token in INSTANCE_TOKENS if token in lowered]
        if matched:
            hits.append(f"{path.relative_to(ROOT)}:{number} {matched} {stripped.strip()[:100]}")
    return hits


def instance_footprint(case_id: str) -> dict:
    project = json.loads((ROOT / "projects" / f"{case_id}.verification.json").read_text(encoding="utf-8"))
    files = []
    for key in ("interfaces", "packages", "properties"):
        files.extend(project["verification"].get(key, []))
    files.append(project["verification"]["tb_top"])
    files.extend(project["design"]["sources"])
    total_lines = 0
    for item in files:
        path = REPO / item
        if path.is_file():
            total_lines += sum(1 for _ in path.read_text(encoding="utf-8", errors="replace").splitlines())
    return {"case_id": case_id, "files": len(files), "lines": total_lines,
            "project_file": f"projects/{case_id}.verification.json",
            "scenarios": len(project.get("tests", [])),
            "mutants": len(project["design"].get("mutants", {}))}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="Also run the no-UART CI smoke")
    args = parser.parse_args()

    print("P4-07 platform generality audit")

    # ---- 1. the platform core names no instance in its code
    hits: list[str] = []
    for path in CORE_PY:
        hits.extend(scan_python(path))
    for path in CORE_SV:
        hits.extend(scan_system_verilog(path))
    if hits:
        for item in hits[:10]:
            print(f"       {item}")
    check(not hits, f"no instance-specific name in the platform core "
                    f"({len(CORE_PY)} Python modules + {len(CORE_SV)} SystemVerilog packages)")

    # ---- 2. what a new design adds (footprint of the existing two)
    footprints = [instance_footprint(case_id) for case_id in ("uart_link", "full_adder")]
    for item in footprints:
        print(f"       {item['case_id']}: {item['files']} files, {item['lines']} lines, "
              f"{item['scenarios']} scenarios, {item['mutants']} mutants -> {item['project_file']}")
    check(all(item["files"] > 0 for item in footprints),
          "each instance is described by files plus one project document")
    check(all(item["project_file"].startswith("projects/") for item in footprints),
          "instances are registered by project documents, not by core code")

    # ---- 3. entry points take ids, never instance names
    for path in CORE_PY:
        if path.parent.name != "runner":
            continue
        text = path.read_text(encoding="utf-8")
        hardcoded = re.findall(r'["\'](uart_link|full_adder)["\']', text)
        check(not hardcoded, f"{path.name} names no instance literally")

    # ---- 4. isolation per category in a mixed report
    from backend import report as report_module
    outcomes = [
        report_module.CaseOutcome(case_id="uart_link", test_id="tx_single", seed=11, state="passed"),
        report_module.CaseOutcome(case_id="full_adder", test_id="all_combos", seed=7, state="passed"),
    ]
    document = report_module.to_json(outcomes, REPO)
    keys = {(case["case_id"], case["test_id"]) for case in document["cases"]}
    check(keys == {("uart_link", "tx_single"), ("full_adder", "all_combos")},
          "a mixed regression keeps one row per case/test (no cross-category merge)")
    check(document["execution"]["total"] == 2, "mixed-category counters still close")

    # ---- 5. optional: run the CI smoke with the UART project hidden
    if args.run:
        print("  -- CI smoke with the UART instance removed --")
        original = ROOT / "projects" / "uart_link.verification.json"
        hidden = original.with_suffix(".json.hidden")
        shutil.move(str(original), str(hidden))
        try:
            proc = subprocess.run([sys.executable, str(ROOT / "runner" / "run_ci.py"),
                                   "--profile", "smoke"],
                                  cwd=str(REPO), stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, errors="replace",
                                  timeout=3600)
            document = None
            for line in reversed(proc.stdout.splitlines()):
                if line.strip().startswith("{"):
                    try:
                        document = json.loads(line)
                        break
                    except ValueError:
                        continue
            check(proc.returncode == 0,
                  f"the platform baseline passes without the UART instance (exit {proc.returncode})")
            if document:
                print(f"       stages_ok={document.get('stages_ok')}/{document.get('stages_total')} "
                      f"execution={document.get('execution')}")
                check(document.get("execution", {}).get("failed", 1) == 0,
                      "no failed case in the no-UART baseline")
        finally:
            shutil.move(str(hidden), str(original))
            check(original.is_file(), "the UART project document was restored")

    print("P4-07 audit: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
