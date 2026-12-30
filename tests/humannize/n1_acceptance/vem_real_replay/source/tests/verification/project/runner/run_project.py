#!/usr/bin/env python3
"""SigFlow P2 -- single controlled entry point for a verification project.

One loader and one execution path serve every design class. A project is a JSON
description (``projects/*.verification.json``) that names the design sources, the
UVM interface/package/tb sources, the component dependencies, the configuration,
the test/scenario catalog, and the REQ -> check -> scenario -> coverage mapping.

Guarantees implemented here:
  * verification failure is reported separately from the process exit code;
  * a missing log, a timeout, a missing expected marker, or a missing scoreboard
    summary can never be reported as a pass;
  * every attempt keeps its build log, per-scenario run log, structured result and
    a run manifest (inputs + tool identity + commands) for replay.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent          # tests/verification/project
REPO = ROOT.parent.parent.parent                       # repository root
PROJECTS = ROOT / "projects"

if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from backend import (  # noqa: E402  (path configured above)
    BuildCache,
    Toolchain,
    ToolchainError,
    artifacts as artifact_registry,
    classify_build,
    classify_run,
    compute_key,
)


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def normalized(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def write_json(path: Path, data: Any) -> None:
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def run_command(command: list[str], *, cwd: Path, env: dict[str, str], timeout: int) -> tuple[int | None, str, bool]:
    """Return (exit_code, combined_output, timed_out)."""
    options: dict[str, Any] = {}
    if os.name == "nt":
        options["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        options["start_new_session"] = True
    process = subprocess.Popen(
        command, cwd=cwd, env=env,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, errors="replace", **options,
    )
    try:
        out, err = process.communicate(timeout=timeout)
        return process.returncode, out + err, False
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            taskkill = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "taskkill.exe"
            if taskkill.is_file():
                try:
                    subprocess.run([str(taskkill), "/PID", str(process.pid), "/T", "/F"],
                                   capture_output=True, text=True, timeout=30, check=False)
                except (OSError, subprocess.TimeoutExpired):
                    pass
            if process.poll() is None:
                process.kill()
        else:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        out, err = process.communicate()
        return None, (out or "") + (err or "") + "\nPROCESS_TIMEOUT\n", True


# ---------------------------------------------------------------------------
# run log parsing
# ---------------------------------------------------------------------------
def parse_uvm_counts(text: str) -> tuple[dict[str, int], dict[str, int]]:
    severity: dict[str, int] = {}
    ids: dict[str, int] = {}
    section: str | None = None
    for line in text.splitlines():
        if "** Report counts by severity" in line:
            section = "severity"
            continue
        if "** Report counts by id" in line:
            section = "id"
            continue
        if line.lstrip().startswith("**"):
            section = None
            continue
        if section == "severity":
            match = re.match(r"^\s*(UVM_INFO|UVM_WARNING|UVM_ERROR|UVM_FATAL)\s*:\s*(\d+)\s*$", line)
            if match:
                severity[match.group(1)] = int(match.group(2))
        elif section == "id":
            match = re.match(r"^\s*\[([^\]]+)\]\s+(\d+)\s*$", line)
            if match:
                ids[match.group(1)] = int(match.group(2))
    return severity, ids


SCOREBOARD_RE = re.compile(
    r"^SF_SCOREBOARD scope=(\S+) matched=(\d+) mismatch=(\d+) missing=(\d+)"
    r" duplicate=(\d+) unexpected=(\d+) reset=(\d+) timeout=(\d+) pass=(\d+)$"
)
DIAG_RE = re.compile(r"^SF_DIAG kind=(\S+) scope=(\S*) detail=(.*)$")
COVERAGE_RE = re.compile(
    r"^SF_COVERAGE name=(?P<name>\S+) instance=(?P<inst>\S*) (?P<rest>.*?)"
    r"samples=(?P<samples>\d+) coverage=(?P<coverage>[0-9.]+)"
)


def parse_run(text: str) -> dict[str, Any]:
    severity, ids = parse_uvm_counts(text)
    error_ids = re.findall(r"(?m)^\s*UVM_ERROR\s+.*?\[([^\]\r\n]+)\]", text)
    fatal_ids = re.findall(r"(?m)^\s*UVM_FATAL\s+.*?\[([^\]\r\n]+)\]", text)
    scoreboards: list[dict[str, Any]] = []
    coverage: list[dict[str, Any]] = []
    diagnostics: dict[str, int] = {}
    case_markers: list[str] = []
    for line in text.splitlines():
        stripped = line.strip()
        match = SCOREBOARD_RE.match(stripped)
        if match:
            scoreboards.append({
                "scope": match.group(1),
                "matched": int(match.group(2)),
                "mismatch": int(match.group(3)),
                "missing": int(match.group(4)),
                "duplicate": int(match.group(5)),
                "unexpected": int(match.group(6)),
                "reset": int(match.group(7)),
                "timeout": int(match.group(8)),
                "pass": int(match.group(9)),
            })
            continue
        match = COVERAGE_RE.match(stripped)
        if match:
            coverage.append({
                "name": match.group("name"),
                "instance": match.group("inst"),
                "samples": int(match.group("samples")),
                "coverage": float(match.group("coverage")),
                "declared": match.group("rest").strip(),
            })
            continue
        match = DIAG_RE.match(stripped)
        if match:
            kind = match.group(1)
            diagnostics[kind] = diagnostics.get(kind, 0) + 1
            continue
        if stripped.startswith("SF_CASE_PASS") or stripped.startswith("SF_CASE_FAIL"):
            case_markers.append(stripped)
    return {
        "severity_counts": severity,
        "id_counts": ids,
        "error_ids": error_ids,
        "fatal_ids": fatal_ids,
        "scoreboards": scoreboards,
        "coverage": coverage,
        "diagnostics": diagnostics,
        "case_markers": case_markers,
        "has_scoreboard": bool(scoreboards),
    }


BIN_RE = re.compile(
    r"^C '\x01t\x02covergroup\x01page\x02(?P<page>\S+?).*?"
    r"\x01bin\x02(?P<bin>[^\x01]*).*?' (?P<count>\d+)\s*$"
)


def parse_coverage_bins(path: Path) -> list[dict]:
    """Per-bin covergroup counts from coverage.dat (SystemC::Coverage-3).

    Records look like: C '\x01t\x02covergroup\x01page\x02v_covergroup/cg_x ... \x01bin\x02low
    \x01h\x02cg_x.cp.low' 2
    The hierarchy field is the stable bin identity; the page names the covergroup.
    """
    bins = []
    if not path.is_file():
        return bins
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not raw.startswith("C '") or "covergroup" not in raw:
            continue
        fields = {}
        body_start = raw.find("'")
        body_end = raw.rfind("'")
        if body_start < 0 or body_end <= body_start:
            continue
        for segment in raw[body_start + 1:body_end].split("\x01"):
            if len(segment) >= 2 and segment[1] == "\x02":
                fields[segment[0]] = segment[2:]
        if "bin" not in fields:
            continue
        count_text = raw[body_end + 1:].strip()
        bins.append({
            "group": fields.get("page", "").split("/")[-1],
            "bin": fields["bin"],
            "hierarchy": fields.get("h", ""),
            "count": int(count_text) if count_text.isdigit() else 0,
        })
    return bins


def has_summary(text: str) -> bool:
    return "** Report counts by severity" in text or "UVM Report Summary" in text


# ---------------------------------------------------------------------------
# project loading
# ---------------------------------------------------------------------------
def load_projects(extra_files: list[Path] | None = None) -> list[tuple[Path, dict[str, Any]]]:
    projects: list[tuple[Path, dict[str, Any]]] = []
    for path in sorted(PROJECTS.glob("*.verification.json")):
        projects.append((path, json.loads(path.read_text(encoding="utf-8"))))
    # A proposal lives outside projects/ (isolated workspace), so it is added explicitly
    # instead of being copied into the repository.
    for path in extra_files or []:
        projects.append((Path(path), json.loads(Path(path).read_text(encoding="utf-8"))))
    return projects


def resolve(rel: str) -> Path:
    return (REPO / rel).resolve()


def merged_config(project: dict[str, Any], test: dict[str, Any]) -> dict[str, Any]:
    config = dict(project.get("config", {}))
    config.update(test.get("config", {}))
    return config


def config_args(config: dict[str, Any]) -> list[str]:
    args: list[str] = []
    for key, value in config.items():
        name = f"SF_{key.upper()}"
        if isinstance(value, bool):
            args.append(f"+{name}={1 if value else 0}")
        else:
            args.append(f"+{name}={value}")
    return args


def design_sources(project: dict[str, Any], test: dict[str, Any]) -> list[Path]:
    design = project["design"]
    mutant = test.get("mutant")
    if mutant:
        mutant_sources = design.get("mutants", {}).get(mutant)
        if not mutant_sources:
            raise SystemExit(f"unknown mutant '{mutant}' in project {project['case_id']}")
        return [resolve(item) for item in mutant_sources]
    return [resolve(item) for item in design["sources"]]


def build_command(project: dict[str, Any], sources: list[Path], mdir: Path,
                  env: dict[str, str], cxx_flags: str = "") -> list[str]:
    verification = project["verification"]
    command = [
        env.get("SIGFLOW_VERILATOR_BIN", ""),
        "--binary", "--timing", "--build-jobs", "1",
        "--Mdir", normalized(mdir),
        "--top-module", verification["tb_top_module"],
        "--trace", "--assert", "-Wno-fatal", "-DUVM_NO_DPI",
        f"-I{normalized(Path(env['SIGFLOW_UVM_SRC']))}",
        normalized(Path(env["SIGFLOW_UVM_SRC"]) / "uvm_pkg.sv"),
    ]
    # Per-project instrumentation switch: --coverage only where the generated objects
    # stay inside the MinGW section limit (see the project README, P3 notes).
    if project.get("verification", {}).get("coverage", False):
        command.extend(["--coverage", "--output-split", "20000", "--output-split-cfuncs", "20000"])

    command.extend(normalized(resolve(item)) for item in verification["interfaces"])
    command.extend(normalized(resolve(item)) for item in verification["packages"])
    command.extend(normalized(resolve(item)) for item in verification.get("properties", []))
    command.extend(normalized(path) for path in sources)
    command.append(normalized(resolve(verification["tb_top"])))
    # C++ optimisation for the generated model: project default, overridable per run.
    flags = cxx_flags or verification.get("cxx_flags", "")
    if flags:
        command.extend(["-CFLAGS", flags])
    return command


# ---------------------------------------------------------------------------
# scenario execution
# ---------------------------------------------------------------------------
def evaluate_scenario(
    test: dict[str, Any],
    parsed: dict[str, Any],
    text: str,
    exit_code: int | None,
    timed_out: bool,
) -> dict[str, Any]:
    expect = test.get("expect", "pass")
    expected_markers = test.get("markers", [])
    observed_markers = [m for m in expected_markers if m in text]
    missing_markers = [m for m in expected_markers if m not in text]
    expected_errors = test.get("error_ids", [])
    missing_errors = [e for e in expected_errors if e not in parsed["error_ids"]]
    min_matched = test.get("min_matched")

    process_exit_ok = (exit_code == 0) and not timed_out
    verification_failed = (
        bool(parsed["error_ids"])
        or bool(parsed["fatal_ids"])
        or any(item["pass"] == 0 for item in parsed["scoreboards"])
    )

    reasons: list[str] = []
    if timed_out:
        reasons.append("timeout")
    if exit_code is None:
        reasons.append("no_process_exit")
    elif exit_code != 0:
        reasons.append(f"process_exit={exit_code}")
    if missing_markers:
        reasons.append(f"missing_markers={missing_markers}")

    absent_markers = test.get("absent_markers", [])
    present_absent = [item for item in absent_markers if item in text]
    if present_absent:
        reasons.append(f"unexpected_markers={present_absent}")

    require_scoreboard = test.get("require_scoreboard", True)

    if expect == "pass":
        if not has_summary(text):
            reasons.append("uvm_summary_missing")
        if require_scoreboard and not parsed["has_scoreboard"]:
            reasons.append("scoreboard_summary_missing")
        if parsed["error_ids"] or parsed["fatal_ids"]:
            reasons.append(f"unexpected_uvm_errors={parsed['error_ids']}")
        if any(item["pass"] == 0 for item in parsed["scoreboards"]):
            reasons.append("scoreboard_not_passing")
        if "SF_CASE_PASS" not in text:
            reasons.append("case_pass_marker_missing")
        for name, floor in (test.get("min_coverage") or {}).items():
            seen = [item for item in parsed["coverage"] if item["name"] == name]
            if not seen:
                reasons.append(f"coverage_group_missing={name}")
                continue
            best = max(item["coverage"] for item in seen)
            if best < float(floor):
                reasons.append(f"coverage={best}<min_coverage={floor} ({name})")
        if min_matched is not None:
            total_matched = sum(item["matched"] for item in parsed["scoreboards"])
            if total_matched < int(min_matched):
                reasons.append(f"total_matched={total_matched}<min_matched={min_matched}")
    elif expect == "verification_fail":
        if not has_summary(text):
            reasons.append("uvm_summary_missing")
        if require_scoreboard and not parsed["has_scoreboard"]:
            reasons.append("scoreboard_summary_missing")
        if missing_errors:
            reasons.append(f"missing_expected_error_ids={missing_errors}")
        if not any(item["pass"] == 0 for item in parsed["scoreboards"]):
            reasons.append("scoreboard_failure_not_observed")
    elif expect == "assertion_fail":
        # The design violates a property but the behavioural checkers may still be
        # satisfied (that is exactly the gap an assertion closes), so only the
        # assertion evidence and a clean process are required.
        if not has_summary(text):
            reasons.append("uvm_summary_missing")
        if parsed["fatal_ids"]:
            reasons.append(f"unexpected_fatal={parsed['fatal_ids']}")
        if "SF_ASSERT_VIOLATION" not in text:
            reasons.append("no_assertion_violation_observed")
    elif expect == "uvm_fatal":
        # A configuration or binding rejection ends the run with a fatal before a
        # report summary exists, so only the fatal id and the declared markers are
        # required; the generic summary/scoreboard requirements do not apply.
        expected_fatals = test.get("fatal_ids", [])
        missing_fatals = [item for item in expected_fatals if item not in parsed["fatal_ids"]]
        if not expected_fatals:
            reasons.append("uvm_fatal_expectation_without_fatal_ids")
        if missing_fatals:
            reasons.append(f"missing_expected_fatal_ids={missing_fatals}")
    else:
        reasons.append(f"unknown_expect='{expect}'")

    status = "PASS" if not reasons else "FAIL"
    return {
        "id": test["id"],
        "test": test["test"],
        "expect": expect,
        "status": status,
        "reasons": reasons,
        "process_exit_ok": process_exit_ok,
        "verification_failed": verification_failed,
        "expected_markers": expected_markers,
        "observed_markers": observed_markers,
        "expected_absent_markers": absent_markers,
        "observed_absent_markers": present_absent,
        "missing_markers": missing_markers,
        "expected_error_ids": expected_errors,
        "expected_fatal_ids": test.get("fatal_ids", []),
        "observed_error_ids": parsed["error_ids"],
        "observed_fatal_ids": parsed["fatal_ids"],
        "severity_counts": parsed["severity_counts"],
        "id_counts": parsed["id_counts"],
        "scoreboards": parsed["scoreboards"],
        "coverage": parsed["coverage"],
        "diagnostics": parsed["diagnostics"],
        "case_markers": parsed["case_markers"],
    }


def run_project(project_path: Path, project: dict[str, Any], args: argparse.Namespace) -> dict[str, Any]:
    case_id = project["case_id"]
    attempt_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ") + "-" + uuid.uuid4().hex[:8]
    case_dir = args.artifact_dir.resolve() / case_id / attempt_id
    case_dir.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    required = ["SIGFLOW_VERILATOR_BIN", "SIGFLOW_VERILATOR_ROOT", "SIGFLOW_UVM_SRC"]
    missing_env = [name for name in required if not env.get(name)]
    if missing_env:
        result = {
            "schema": "sigflow.project-result.v1",
            "case_id": case_id,
            "attempt_id": attempt_id,
            "verdict": "BLOCKED",
            "summary": f"missing environment: {missing_env}",
            "scenarios": [],
        }
        write_json(case_dir / "result.json", result)
        return result

    env["VERILATOR_ROOT"] = normalized(Path(env["SIGFLOW_VERILATOR_ROOT"]))

    tests = project["tests"]
    if args.test:
        wanted = set(args.test)
        tests = [item for item in tests if item["id"] in wanted]
        unknown = wanted - {item["id"] for item in project["tests"]}
        if unknown:
            raise SystemExit(f"unknown test id(s): {', '.join(sorted(unknown))}")

    seed = args.seed
    # P4-01: one discovery point for every tool, with the fingerprint that can change
    # a build. The legacy flat keys stay so existing consumers keep working.
    try:
        toolchain = Toolchain.discover(env)
    except ToolchainError as exc:
        result = {
            "schema": "sigflow.project-result.v1",
            "case_id": case_id,
            "attempt_id": attempt_id,
            "verdict": "BLOCKED",
            "summary": f"toolchain error: {exc}",
            "scenarios": [],
        }
        write_json(case_dir / "result.json", result)
        return result

    tool = {
        "verilator_binary": toolchain.verilator.path,
        "verilator_sha256": toolchain.verilator.sha256,
        "verilator_version": toolchain.verilator.version,
        "verilator_root": normalized(Path(env["SIGFLOW_VERILATOR_ROOT"])),
        "uvm_src": toolchain.uvm.path,
        "uvm_revision": toolchain.uvm.version,
        "cxx": toolchain.cxx.path,
        "cxx_version": toolchain.cxx.version,
        "cxxflags": env.get("CXXFLAGS", ""),
        "uvm_define": "UVM_NO_DPI",
    }

    result: dict[str, Any] = {
        "schema": "sigflow.project-result.v1",
        "case_id": case_id,
        "title": project.get("title", ""),
        "project_file": normalized(project_path),
        "project_sha256": sha256(project_path),
        "attempt_id": attempt_id,
        "seed": seed,
        "tool": tool,
        "toolchain": toolchain.as_dict(),
        "started_at_utc": iso_now(),
        "finished_at_utc": None,
        "verdict": "ERROR",
        "scenarios": [],
        "builds": [],
        "summary": "",
    }

    groups: dict[str, dict[str, Any]] = {}
    for test in tests:
        sources = design_sources(project, test)
        key = "|".join(normalized(path) for path in sources)
        group = groups.setdefault(key, {"sources": sources, "tests": [], "build_dir": None, "exit": None})
        group["tests"].append(test)

    cache_root = args.cache_dir if isinstance(args.cache_dir, Path) else ROOT / ".artifacts" / "build-cache"
    cache = BuildCache(cache_root, enabled=not args.no_cache)
    cache_enabled = not args.no_cache
    include_dirs = [resolve(item) for item in (project.get("verification", {}).get("includes") or [])]
    base_flags = ["--binary", "--timing", "--build-jobs", "1", "--trace", "--assert",
                  "-Wno-fatal", "-DUVM_NO_DPI"]

    all_ok = True
    for index, (key, group) in enumerate(groups.items()):
        # Object directories can be relocated to a short path: the evidence tree is
        # deep by design (case/attempt/...), and Windows refuses paths over ~260
        # characters, which the generated UVM file names hit first.
        if args.object_root:
            object_root = Path(args.object_root).resolve()
            build_dir = object_root / f"{case_id}_{attempt_id.split('-')[0]}_{index}"
        else:
            build_dir = case_dir / f"obj_{index}"
        build_dir.mkdir(parents=True, exist_ok=True)
        top_module = project["verification"]["tb_top_module"]

        cache_sources = (
            [resolve(item) for item in project["verification"]["interfaces"]]
            + [resolve(item) for item in project["verification"]["packages"]]
            + [resolve(item) for item in project["verification"].get("properties", [])]
            + list(group["sources"])
            + [resolve(project["verification"]["tb_top"])]
        )
        coverage_flag = bool(project.get("verification", {}).get("coverage", False))
        cache_key, cache_manifest = compute_key(
            toolchain=toolchain,
            sources=cache_sources,
            includes=include_dirs,
            defines=["UVM_NO_DPI"],
            flags=(base_flags
                   + (["--coverage"] if coverage_flag else [])
                   + ([f"-CFLAGS={args.cxx_flags}"]
                      if args.cxx_flags else
                      ([f"-CFLAGS={project['verification']['cxx_flags']}"]
                       if project["verification"].get("cxx_flags") else []))),
            top_module=top_module,
        )
        lookup = cache.lookup(cache_key, cache_manifest, top_module)

        build_record: dict[str, Any] = {
            "index": index,
            "sources": [normalized(path) for path in group["sources"]],
            "sources_sha256": {normalized(path): sha256(path) for path in group["sources"]},
            "cache": {
                "key": cache_key,
                "hit": lookup.hit,
                "reason": lookup.reason,
                "entry": normalized(lookup.directory) if (lookup.hit and lookup.directory) else None,
                "sources_digest": cache_manifest["sources"],
                # Metadata only: the project file hash is not part of the key, because a
                # scenario or title edit cannot change the built model.
                "project_sha256": result["project_sha256"],
            },
        }

        if lookup.hit:
            executable = lookup.executable
            group["build_dir"] = lookup.directory
            group["exit"] = 0
            build_record.update({
                "exit_code": 0, "timed_out": False, "log": None, "command": None,
                "stage": "none", "diagnostics": [],
                "detail": "build served from the content-addressed cache",
            })
            (case_dir / f"build_{index}.log").write_text(
                f"CACHE HIT key={cache_key}\nentry={normalized(lookup.directory)}\n"
                f"reused executable={normalized(executable)}\n", encoding="utf-8")
        else:
            if lookup.directory is not None and lookup.directory.exists():
                shutil.rmtree(lookup.directory, ignore_errors=True)
            command = build_command(project, group["sources"], build_dir, env,
                                    cxx_flags=args.cxx_flags)
            build_log = case_dir / f"build_{index}.log"
            exit_code, output, timed_out = run_command(
                command, cwd=case_dir, env=env, timeout=args.build_timeout)
            build_log.write_text(output, encoding="utf-8")
            diagnosis = classify_build(output, exit_code, timed_out)
            group["build_dir"] = build_dir
            group["exit"] = exit_code
            build_record.update({
                "command": command,
                "exit_code": exit_code,
                "timed_out": timed_out,
                "log": normalized(build_log),
                "stage": diagnosis.stage,
                "diagnostics": diagnosis.diagnostics,
                "detail": diagnosis.detail,
            })
            executable = build_dir / f"V{top_module}"
            if os.name == "nt":
                executable = executable.with_suffix(".exe")
            if exit_code == 0 and not timed_out and executable.is_file() and cache_enabled:
                try:
                    cache.store(cache_key, cache_manifest, build_dir, top_module)
                    build_record["cache"]["stored"] = True
                except OSError as exc:
                    build_record["cache"]["stored"] = False
                    build_record["cache"]["store_error"] = str(exc)

        result["builds"].append(build_record)
        exit_code = build_record["exit_code"]
        timed_out = build_record.get("timed_out", False)

        for test in group["tests"]:
            scenario: dict[str, Any]
            if exit_code != 0 or timed_out or not executable.is_file():
                scenario = {
                    "id": test["id"], "test": test["test"], "expect": test.get("expect", "pass"),
                    "status": "FAIL",
                    "reasons": ["build_failed" if not timed_out else "build_timeout"],
                    "build_index": index,
                }
                notrun_log = case_dir / f"run_{test['id']}.log"
                notrun_log.write_text(
                    "NOT_RUN: build did not produce an executable\n", encoding="utf-8")
                # P4-03: a build-stage failure expects the build log only; the run log
                # exists as a placeholder and is registered as not-expected.
                build_stage = (result["builds"][index].get("stage") or "build") if result["builds"] else "build"
                build_artifacts = [
                    artifact_registry.register("build_log", result["builds"][index].get("log"),
                                               expected=True),
                    artifact_registry.register("run_log", notrun_log, expected=False,
                                               note="placeholder: the attempt never ran"),
                ]
                scenario["artifacts"] = [item.as_dict() for item in build_artifacts]
                artifact_verdict = artifact_registry.judge(build_artifacts, stage=build_stage, profile={})
                scenario["artifact_verdict"] = artifact_verdict.as_dict()
                if not artifact_verdict.ok:
                    scenario["reasons"].extend(artifact_verdict.reasons)
                all_ok = False
                result["scenarios"].append(scenario)
                continue

            config = merged_config(project, test)
            wave_path = case_dir / f"wave_{test['id']}.vcd"
            cov_dir = case_dir / f"cov_{test['id']}"
            cov_dir.mkdir(exist_ok=True)
            run_args = [
                f"+UVM_TESTNAME={test['test']}",
                f"+SF_SEED={seed}",
                f"+SF_WAVE={normalized(wave_path)}",
                *config_args(config),
                *test.get("args", []),
            ]
            run_log = case_dir / f"run_{test['id']}.log"
            # Each scenario runs in its own directory so its coverage.dat is separate.
            run_exit, run_text, run_timed_out = run_command(
                [str(executable), *run_args], cwd=cov_dir, env=env, timeout=args.run_timeout)
            run_log.write_text(run_text, encoding="utf-8")
            parsed = parse_run(run_text)
            scenario = evaluate_scenario(test, parsed, run_text, run_exit, run_timed_out)
            run_diagnosis = classify_run(run_text, run_exit, run_timed_out)
            scenario["stage"] = run_diagnosis.stage if scenario["status"] != "PASS" else "none"
            scenario["diagnostics"] = run_diagnosis.diagnostics
            scenario["build_index"] = index
            scenario["config"] = config
            scenario["run_args"] = run_args
            scenario["run_exit_code"] = run_exit
            scenario["timed_out"] = run_timed_out
            scenario["run_log"] = normalized(run_log)
            coverage_bins = parse_coverage_bins(cov_dir / "coverage.dat")
            scenario["coverage_bins"] = coverage_bins
            scenario["coverage_dat"] = (
                normalized(cov_dir / "coverage.dat") if (cov_dir / "coverage.dat").is_file() else None
            )
            # The waveform is an artifact, never a verdict input: its presence, hash
            # and size are recorded so a missing dump is visible without masking a
            # functional result.
            if wave_path.is_file():
                scenario["wave"] = normalized(wave_path)
                scenario["wave_bytes"] = wave_path.stat().st_size
            else:
                scenario["wave"] = None
                scenario["wave_bytes"] = 0

            # P4-03: expected artifacts follow the stage and the profile. The harness
            # always traces, and coverage is expected only when the project enables it.
            profile = {"trace": True,
                       "coverage": bool(project.get("verification", {}).get("coverage", False))}
            expected_kinds = artifact_registry.expected_kinds(stage="run", profile=profile)
            run_artifacts = [
                artifact_registry.register("run_log", run_log, expected="run_log" in expected_kinds),
                artifact_registry.register("wave", wave_path, expected="wave" in expected_kinds),
                artifact_registry.register("coverage", cov_dir / "coverage.dat",
                                           expected="coverage" in expected_kinds),
            ]
            scenario["artifacts"] = [item.as_dict() for item in run_artifacts]
            artifact_verdict = artifact_registry.judge(run_artifacts, stage="run", profile=profile)
            scenario["artifact_verdict"] = artifact_verdict.as_dict()
            # A missing expected artifact is a failure even when the process was clean:
            # "ran" is not the same as "produced the evidence the profile requires".
            if not artifact_verdict.ok:
                scenario["status"] = "FAIL"
                scenario["reasons"].extend(artifact_verdict.reasons)
            if scenario["status"] != "PASS":
                all_ok = False
            result["scenarios"].append(scenario)

    if args.prune_objects:
        for group in groups.values():
            build_dir = group.get("build_dir")
            if build_dir and build_dir.is_dir():
                shutil.rmtree(build_dir, ignore_errors=True)

    result["cache"] = cache.stats()
    result["verdict"] = "PASS" if all_ok else "FAIL"
    passed = sum(1 for item in result["scenarios"] if item["status"] == "PASS")
    result["summary"] = f"{passed}/{len(result['scenarios'])} scenarios matched their expected outcome"
    result["finished_at_utc"] = iso_now()
    write_json(case_dir / "result.json", result)

    manifest = {
        "schema": "sigflow.run-manifest.v1",
        "case_id": case_id,
        "attempt_id": attempt_id,
        "seed": seed,
        "project_file": normalized(project_path),
        "project_sha256": result["project_sha256"],
        "tool": tool,
        "builds": result["builds"],
        "scenarios": [
            {
                "id": item["id"], "test": item["test"], "status": item["status"],
                "run_args": item.get("run_args", []), "run_log": item.get("run_log"),
                "wave": item.get("wave"), "wave_bytes": item.get("wave_bytes", 0),
                "scoreboards": item.get("scoreboards", []),
                "coverage": item.get("coverage", []),
                "coverage_bins": item.get("coverage_bins", []),
            }
            for item in result["scenarios"]
        ],
        "verdict": result["verdict"],
    }
    write_json(case_dir / "run_manifest.json", manifest)
    result["attempt_dir"] = normalized(case_dir)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list", action="store_true", help="List projects and their test/scenario ids")
    parser.add_argument("--project", action="append", help="Project case id; repeat to select several")
    parser.add_argument("--project-file", action="append", default=None, type=Path,
                        help="Load an additional project document from this path (isolated "
                             "proposals, P6-03); the file is never copied into projects/")
    parser.add_argument("--test", action="append", help="Scenario id inside the selected project")
    parser.add_argument("--seed", type=int, default=1, help="Seed passed to every scenario")
    parser.add_argument("--artifact-dir", type=Path, default=ROOT / ".artifacts")
    parser.add_argument("--build-timeout", type=int, default=1800)
    parser.add_argument(
        "--prune-objects",
        action="store_true",
        help="Remove the per-attempt Verilator object directories after the run; logs, "
             "result.json, run_manifest.json and waveforms are kept.",
    )
    parser.add_argument("--run-timeout", type=int, default=180)
    parser.add_argument("--object-root", type=Path, default=None,
                        help="Place Verilator object directories under this short path instead of "
                             "the deep evidence tree (Windows path-length relief)")
    parser.add_argument("--cache-dir", type=Path, default=ROOT / ".artifacts" / "build-cache",
                        help="Content-addressed build cache root (P4-01)")
    parser.add_argument("--no-cache", action="store_true",
                        help="Ignore and do not populate the build cache")
    parser.add_argument("--cxx-flags", default="",
                        help="Override the generated model's C++ optimisation flags, e.g. -O0 "
                             "when memory is tight (P4-04 resource control)")
    args = parser.parse_args()

    projects = load_projects(args.project_file)
    if args.list:
        for path, project in projects:
            print(f"{project['case_id']}: {project.get('title', '')}")
            for test in project["tests"]:
                print(f"  - {test['id']} (uvm test {test['test']}, expect {test.get('expect', 'pass')})")
        return 0

    selected = [(path, project) for path, project in projects
                if not args.project or project["case_id"] in set(args.project)]
    unknown = set(args.project or []) - {project["case_id"] for _, project in projects}
    if unknown:
        parser.error(f"unknown project id(s): {', '.join(sorted(unknown))}")
    if not selected:
        parser.error("no project selected")

    outcomes = []
    for path, project in selected:
        outcomes.append(run_project(path, project, args))
    for outcome in outcomes:
        print(f"{outcome['case_id']}: {outcome['verdict']} — {outcome.get('summary', '')}")
        if outcome.get("attempt_dir"):
            print(f"  evidence: {outcome['attempt_dir']}")
    return 0 if all(item["verdict"] == "PASS" for item in outcomes) else 1


if __name__ == "__main__":
    raise SystemExit(main())
