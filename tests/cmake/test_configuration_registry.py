import ast
import csv
import json
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class RegistryTests(unittest.TestCase):
    def test_inventory(self):
        with (ROOT / "docs/project/configuration-items.csv").open(encoding="utf-8-sig", newline="") as stream:
            rows = list(csv.DictReader(stream))
        self.assertEqual(len(rows), len({row["ci_id"] for row in rows}))
        self.assertEqual(26, sum(row["interface"] == "asset" for row in rows))
        for row in rows:
            self.assertNotIn(None, row)
            for key in ("name", "default", "type", "owner", "canonical_path"):
                self.assertTrue(row[key], row["ci_id"])
            if row["status"] == "active":
                self.assertTrue((ROOT / row["canonical_path"]).exists(), row["ci_id"])
        preset = json.loads((ROOT / "CMakePresets.json").read_text())["configurePresets"][0]
        for group in ("cacheVariables", "environment"):
            self.assertEqual({k: v or "清除" for k, v in preset[group].items()},
                             {r["name"]: r["default"] for r in rows if r["interface"] == "preset-" + group})
        names = {r["name"] for r in rows if r["interface"] == "cmake"}
        for name in preset["cacheVariables"]:
            if name.startswith("SIGFLOW_"):
                self.assertIn(name, names)
        for folder in ("cmake", "core", "tests", "main", "InnerPlugin"):
            for path in (ROOT / folder).rglob("*"):
                if path.name == "CMakeLists.txt" or path.suffix == ".cmake":
                    self.check_options(path, names)
        self.check_options(ROOT / "CMakeLists.txt", names)
        self.check_cli(rows)

    def check_cli(self, rows):
        declared = {(r["canonical_path"], r["name"]): r["old_name"] for r in rows
                    if r["interface"] == "cli-python"}
        for folder in ("agent/src", "agent/scripts", "tools", "sigflowAgent/tools",
                       "sigflowAgent/sigflow_teaching_core", "sigflowAgent/examples",
                       "sigflowAgent/ua10_module/examples"):
            for path in (ROOT / folder).rglob("*.py"):
                if "tests" in path.parts or "verilator" in path.parts:
                    continue
                for call in ast.walk(ast.parse(path.read_bytes())):
                    if not (isinstance(call, ast.Call) and isinstance(call.func, ast.Attribute)
                            and call.func.attr == "add_argument" and call.args):
                        continue
                    args = [a.value for a in call.args if isinstance(a, ast.Constant)]
                    if args:
                        key = (path.relative_to(ROOT).as_posix(), max(args, key=len))
                        self.assertIn(key, declared)
                        for alias in declared[key].split("; "):
                            if alias:
                                self.assertIn(alias, args)


    def check_options(self, path, names):
        source = path.read_text(encoding="utf-8-sig")
        for key in re.findall(r"(?m)^\s*option\((\w+)", source):
            self.assertIn(key, names)

    def test_alias_precedence(self):
        module = (ROOT / "cmake/ConfigAliases.cmake").as_posix()
        with tempfile.TemporaryDirectory() as work:
            script = Path(work) / "check.cmake"
            script.write_text(f'cmake_minimum_required(VERSION 3.21)\ninclude("{module}")\n'
                              'option(SIGFLOW_BUILD_VERILOG_ATLAS "test" ON)\n'
                              'if(NOT SIGFLOW_MINGW_ROOT STREQUAL EXPECTED OR SIGFLOW_BUILD_VERILOG_ATLAS OR NOT SIGFLOW_WX_TAG STREQUAL "custom")\n'
                              '  message(FATAL_ERROR "alias mismatch")\nendif()\n')
            for extra, expected in [([], "old"), (["-DSIGFLOW_MINGW_ROOT=new"], "new")]:
                run = subprocess.run(["cmake", "-DMINGW_ROOT=old", "-DSIGFLOW_WX_FETCH_TAG=custom", "-DSIGFLOW_VERILOG_ATLAS=OFF",
                                      *extra, "-DEXPECTED=" + expected, "-P", str(script)],
                                     capture_output=True)
                self.assertEqual(run.returncode, 0, run.stderr)
                self.assertIn(b"deprecated", run.stderr)
