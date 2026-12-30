#!/usr/bin/env python3
"""SigFlow P3 -- single controlled entry point for standalone fixtures.

A fixture is a directory with a ``fixture.json`` describing its sources, top
module, extra tool arguments, extra run arguments, and the markers that must appear
in the run log. This is the same shape as the project runner (locked toolchain,
structured result, run manifest, markers, timeout) for cases that need no UVM:

  * P3-01 SVA semantics matrix   (--assert)
  * P3-04 code-coverage fixture  (--coverage)

Usage:
  python tests/verification/project/runner/run_fixture.py --list
  python tests/verification/project/runner/run_fixture.py --fixture p3-01-sva
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import uuid
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
FIXTURES = ROOT / "fixtures"

if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from backend import (  # noqa: E402  (path configured above)
    BuildCache,
    Toolchain,
    ToolchainError,
    classify_build,
    classify_run,
    compute_key,
)


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def normalized(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def write_json(path: Path, data) -> None:
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def load_fixtures() -> list[tuple[Path, dict]]:
    items = []
    for path in sorted(FIXTURES.glob("*/fixture.json")):
        items.append((path, json.loads(path.read_text(encoding="utf-8"))))
    return items


def run_fixture(fixture_path: Path, spec: dict, args) -> dict:
    name = spec["fixture_id"]
    attempt = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ") + "-" + uuid.uuid4().hex[:8]
    case_dir = (args.artifact_dir / name / attempt).resolve()
    case_dir.mkdir(parents=True, exist_ok=True)
    obj_dir = case_dir / "obj"

    env = os.environ.copy()
    required = ["SIGFLOW_VERILATOR_BIN", "SIGFLOW_VERILATOR_ROOT", "SIGFLOW_UVM_SRC"]
    missing = [item for item in required if not env.get(item)]
    if missing:
        result = {"schema": "sigflow.fixture-result.v1", "fixture_id": name,
                  "attempt_id": attempt, "verdict": "BLOCKED",
                  "summary": f"missing environment: {missing}"}
        write_json(case_dir / "result.json", result)
        return result

    try:
        toolchain = Toolchain.discover(env)
    except ToolchainError as exc:
        result = {"schema": "sigflow.fixture-result.v1", "fixture_id": name,
                  "attempt_id": attempt, "verdict": "BLOCKED",
                  "summary": f"toolchain error: {exc}"}
        write_json(case_dir / "result.json", result)
        return result

    sources = [(fixture_path.parent / item).resolve() for item in spec["sources"]]
    build_args = list(spec.get("build_args", []))
    cache = BuildCache(args.cache_dir, enabled=not args.no_cache)
    cache_key, cache_manifest = compute_key(
        toolchain=toolchain,
        sources=sources,
        includes=[fixture_path.parent],
        defines=[],
        flags=["--binary", "--timing", "--build-jobs", "1", *build_args],
        top_module=spec["top_module"],
        extra={"fixture_id": name},
    )
    lookup = cache.lookup(cache_key, cache_manifest, spec["top_module"])
    build_log = case_dir / "build.log"

    result = {
        "schema": "sigflow.fixture-result.v1",
        "fixture_id": name,
        "title": spec.get("title", ""),
        "attempt_id": attempt,
        "started_at_utc": iso_now(),
        "tool": {
            "verilator_binary": toolchain.verilator.path,
            "verilator_sha256": toolchain.verilator.sha256,
            "verilator_version": toolchain.verilator.version,
            "cxx": toolchain.cxx.path,
            "cxx_version": toolchain.cxx.version,
            "build_args": build_args,
        },
        "toolchain": toolchain.as_dict(),
        "sources": {normalized(path): sha256(path) for path in sources},
        "build": {
            "exit_code": 0,
            "log": None,
            "cache": {
                "key": cache_key,
                "hit": lookup.hit,
                "reason": lookup.reason,
                "entry": normalized(lookup.directory) if (lookup.hit and lookup.directory) else None,
            },
        },
        "run": None,
        "markers": {},
        "verdict": "FAIL",
        "summary": "",
    }

    if lookup.hit:
        executable = lookup.executable
        build_log.write_text(
            f"CACHE HIT key={cache_key}\nentry={normalized(lookup.directory)}\n"
            f"reused executable={normalized(executable)}\n", encoding="utf-8")
        result["build"]["detail"] = "build served from the content-addressed cache"
    else:
        command = [
            toolchain.verilator.path,
            "--binary", "--timing",
            "--build-jobs", "1",
            "--Mdir", normalized(obj_dir),
            "--top-module", spec["top_module"],
            "-Wno-fatal",
            *build_args,
            *[normalized(path) for path in sources],
        ]
        with build_log.open("w", encoding="utf-8") as fh:
            build = subprocess.run(command, cwd=case_dir, env=env, stdout=fh,
                                   stderr=subprocess.STDOUT, timeout=args.build_timeout)
        log_text = build_log.read_text(encoding="utf-8", errors="replace")
        diagnosis = classify_build(log_text, build.returncode, False)
        result["build"].update({
            "command": command,
            "exit_code": build.returncode,
            "log": normalized(build_log),
            "stage": diagnosis.stage,
            "diagnostics": diagnosis.diagnostics,
            "detail": diagnosis.detail,
        })
        executable = obj_dir / f"V{spec['top_module']}"
        if os.name == "nt":
            executable = executable.with_suffix(".exe")
        if build.returncode == 0 and executable.is_file() and not args.no_cache:
            try:
                cache.store(cache_key, cache_manifest, obj_dir, spec["top_module"])
                result["build"]["cache"]["stored"] = True
            except OSError as exc:
                result["build"]["cache"]["stored"] = False
                result["build"]["cache"]["store_error"] = str(exc)

    build_ok = result["build"]["exit_code"] == 0
    result["cache"] = cache.stats()

    if not build_ok or not executable.is_file():
        result["summary"] = "build failed"
        result["finished_at_utc"] = iso_now()
        write_json(case_dir / "result.json", result)
        return result

    run_log = case_dir / "run.log"
    run_command = [str(executable), *spec.get("run_args", ["+verilator+noassert"])]
    timed_out = False
    try:
        with run_log.open("w", encoding="utf-8") as fh:
            proc = subprocess.run(run_command, cwd=case_dir, env=env, stdout=fh,
                                  stderr=subprocess.STDOUT, timeout=args.run_timeout)
        run_exit = proc.returncode
    except subprocess.TimeoutExpired:
        run_exit = None
        timed_out = True

    text = run_log.read_text(encoding="utf-8", errors="replace") if run_log.is_file() else ""
    markers = {}
    for marker in spec.get("markers", []):
        if marker.startswith("regex:"):
            pattern = marker[len("regex:"):]
            matches = re.findall(pattern, text)
            markers[marker] = {"count": len(matches), "sample": matches[:3]}
        else:
            markers[marker] = {"count": text.count(marker)}

    reasons = []
    if timed_out:
        reasons.append("timeout")
    if run_exit != 0:
        reasons.append(f"exit_code={run_exit}")
    for marker, info in markers.items():
        if info["count"] == 0:
            reasons.append(f"marker_missing={marker}")
    for marker in spec.get("absent", []):
        if marker in text:
            reasons.append(f"unexpected_marker={marker}")
    if spec.get("expect_clean", True):
        if "%Error" in text:
            reasons.append("run_reported_error")

    result["run"] = {"command": run_command, "exit_code": run_exit,
                     "timed_out": timed_out, "log": normalized(run_log)}
    result["markers"] = markers
    result["verdict"] = "PASS" if not reasons else "FAIL"
    result["reasons"] = reasons
    result["summary"] = "fixture ran clean" if not reasons else "; ".join(reasons)
    result["finished_at_utc"] = iso_now()
    write_json(case_dir / "result.json", result)

    if args.prune_objects:
        shutil.rmtree(obj_dir, ignore_errors=True)
    result["attempt_dir"] = normalized(case_dir)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--fixture", action="append")
    parser.add_argument("--artifact-dir", type=Path, default=ROOT / ".artifacts")
    parser.add_argument("--build-timeout", type=int, default=1800)
    parser.add_argument("--run-timeout", type=int, default=600)
    parser.add_argument("--prune-objects", action="store_true")
    parser.add_argument("--cache-dir", type=Path, default=ROOT / ".artifacts" / "build-cache")
    parser.add_argument("--no-cache", action="store_true")
    args = parser.parse_args()

    fixtures = load_fixtures()
    if args.list:
        for path, spec in fixtures:
            print(f"{spec['fixture_id']}: {spec.get('title', '')} (top {spec['top_module']})")
        return 0

    selected = [(path, spec) for path, spec in fixtures
                if not args.fixture or spec["fixture_id"] in set(args.fixture)]
    unknown = set(args.fixture or []) - {spec["fixture_id"] for _, spec in fixtures}
    if unknown:
        parser.error(f"unknown fixture id(s): {', '.join(sorted(unknown))}")
    if not selected:
        parser.error("no fixture selected")

    outcomes = [run_fixture(path, spec, args) for path, spec in selected]
    for outcome in outcomes:
        print(f"{outcome['fixture_id']}: {outcome['verdict']} — {outcome.get('summary', '')}")
        if outcome.get("attempt_dir"):
            print(f"  evidence: {outcome['attempt_dir']}")
    return 0 if all(item["verdict"] == "PASS" for item in outcomes) else 1


if __name__ == "__main__":
    raise SystemExit(main())
