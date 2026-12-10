"""SigFlow P4-05 -- structured replay.

A replay spec is the minimum complete description of one attempt: what was executed
(test, seed, config), what it was executed against (revision + toolchain lock), which
build inputs produced the binary, and what outcome is expected. It deliberately does
not contain timestamps or run/attempt UUIDs, because those are execution identity, not
semantics: including them would make two runs of the same defect look different.

`verify()` re-executes a spec and compares the *normalised* outcome (state + failure
signature). Reproduction means the same signature, not the same file contents.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
from dataclasses import dataclass
from pathlib import Path

from .report import FailureSignature, relative_path, signature_of

SPEC_SCHEMA = "sigflow.replay-spec.v1"


@dataclass
class ReplaySpec:
    case_id: str
    test_id: str
    uvm_test: str
    seed: int | None
    config: dict
    sources_digest: dict
    cache_key: str
    project_sha256: str
    toolchain: dict
    expected_state: str
    expected_signature: FailureSignature
    flags: dict
    evidence: str | None = None

    def as_dict(self, repo: Path) -> dict:
        return {
            "schema": SPEC_SCHEMA,
            "case_id": self.case_id,
            "test_id": self.test_id,
            "uvm_test": self.uvm_test,
            "seed": self.seed,
            "config": dict(sorted(self.config.items())),
            "inputs": {
                "sources_digest": dict(sorted(self.sources_digest.items())),
                "cache_key": self.cache_key,
                "project_sha256": self.project_sha256,
            },
            "toolchain": {key: self.toolchain.get(key, "") for key in
                          ("verilator_version", "verilator_sha256", "cxx_version",
                           "uvm_revision", "fingerprint_digest")},
            "flags": dict(sorted(self.flags.items())),
            "expected": {
                "state": self.expected_state,
                "signature": self.expected_signature.as_dict(),
            },
            "evidence": relative_path(self.evidence, repo),
        }


def spec_from_result(result: dict, scenario: dict, repo: Path) -> ReplaySpec:
    """Build a spec from one attempt record, without any execution identity."""
    build = (result.get("builds") or [{}])[0]
    cache = build.get("cache", {})
    tool = result.get("tool", {})
    toolchain = result.get("toolchain", {})
    reasons = list(scenario.get("reasons", []) or [])
    stage = scenario.get("stage") or build.get("stage") or "none"
    expect = scenario.get("expect", "pass")
    status = scenario.get("status", "")
    # A negative scenario that met its expectation is a *design* failure: the run was
    # supposed to fail, so replaying it must reproduce the failure, not a pass.
    design_passed = (status == "PASS" and expect == "pass")
    state = "passed" if design_passed else "failed"
    code = ""
    if not design_passed:
        if not reasons:
            # The expectation matched, so the failure evidence is the observed checker
            # output rather than an expectation mismatch.
            for board in scenario.get("scoreboards") or []:
                if board.get("mismatch"):
                    reasons.append(f"mismatch={board['mismatch']}")
                if board.get("missing"):
                    reasons.append(f"missing={board['missing']}")
                if board.get("duplicate"):
                    reasons.append(f"duplicate={board['duplicate']}")
            for error_id in scenario.get("observed_error_ids") or []:
                reasons.append(f"uvm_error={error_id}")
            log_path = scenario.get("run_log")
            if log_path and Path(log_path).is_file():
                text = Path(log_path).read_text(encoding="utf-8", errors="replace")
                for assert_id in sorted(set(re.findall(r"SF_ASSERT_VIOLATION assert_id=(\S+)", text))):
                    reasons.append(f"assert={assert_id}")
                if "SF_FRAMING_ERRORS" in text:
                    reasons.append("framing_error")
            if not reasons:
                reasons.append(f"negative_expectation={expect}")
        if any(reason.startswith("assert=") for reason in reasons):
            code = "sva_failure"
        elif any(reason.startswith(("mismatch=", "missing=", "duplicate=")) for reason in reasons):
            code = "scoreboard_failure"
        elif any(reason.startswith("build") for reason in reasons):
            code = "build_cpp" if stage == "cpp" else "build_syntax"
        else:
            code = "run_runtime"
    return ReplaySpec(
        case_id=result.get("case_id", ""),
        test_id=scenario.get("id", ""),
        uvm_test=scenario.get("test", ""),
        seed=result.get("seed"),
        config=scenario.get("config", {}) or {},
        sources_digest=cache.get("sources_digest", {}) or {},
        cache_key=cache.get("key", ""),
        project_sha256=result.get("project_sha256", ""),
        toolchain={
            "verilator_version": tool.get("verilator_version", ""),
            "verilator_sha256": tool.get("verilator_sha256", ""),
            "cxx_version": tool.get("cxx_version", ""),
            "uvm_revision": tool.get("uvm_revision", ""),
            "fingerprint_digest": toolchain.get("fingerprint_digest", ""),
        },
        expected_state=state,
        expected_signature=signature_of(reasons, stage, code),
        flags={"args": scenario.get("run_args", [])},
        evidence=scenario.get("run_log"),
    )


def lock_matches(spec: ReplaySpec, current: dict) -> tuple[bool, list[str]]:
    """Compare the toolchain lock against the environment of a replay attempt."""
    problems: list[str] = []
    for key, expected in spec.toolchain.items():
        actual = current.get(key, "")
        if expected and actual and expected != actual:
            problems.append(f"{key}: locked={expected!r} current={actual!r}")
    return (not problems, problems)


def verify(spec: ReplaySpec, *, runner: Path, artifact_dir: Path, repo: Path,
           cxx_flags: str = "", timeout_s: int = 1800, cache_root: Path | None = None) -> dict:
    """Re-execute the spec and compare the normalised outcome.

    The replay goes through the same project runner, so it exercises the same code
    path as the original attempt; nothing is emulated.
    """
    command = [
        str(Path(os.sys.executable)), str(runner),
        "--project", spec.case_id,
        "--test", spec.test_id,
        "--seed", str(spec.seed if spec.seed is not None else 1),
        "--artifact-dir", str(artifact_dir),
    ]
    if cxx_flags:
        command.extend(["--cxx-flags", cxx_flags])
    if cache_root is not None:
        command.extend(["--cache-dir", str(cache_root)])
    proc = subprocess.run(command, cwd=str(repo), stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace",
                          timeout=timeout_s)

    results = sorted(artifact_dir.rglob("result.json"))
    if not results:
        return {
            "reproduced": False,
            "verdict": "no_result",
            "reason": "the replay produced no result document",
            "command": command,
            "exit_code": proc.returncode,
            "output": proc.stdout[-2000:],
        }
    document = json.loads(results[-1].read_text(encoding="utf-8"))
    scenarios = [item for item in document.get("scenarios", []) if item.get("id") == spec.test_id]
    if not scenarios:
        return {
            "reproduced": False,
            "verdict": "no_scenario",
            "reason": f"scenario {spec.test_id} missing from the replay result",
            "command": command,
            "exit_code": proc.returncode,
        }
    replay_spec = spec_from_result(document, scenarios[0], repo)
    same_state = replay_spec.expected_state == spec.expected_state
    same_signature = (replay_spec.expected_signature.signature == spec.expected_signature.signature)
    same_code = replay_spec.expected_signature.code == spec.expected_signature.code
    reproduced = same_state and same_signature and same_code
    return {
        "reproduced": reproduced,
        "verdict": "reproduced" if reproduced else "diverged",
        "expected": {"state": spec.expected_state, "signature": spec.expected_signature.as_dict()},
        "observed": {"state": replay_spec.expected_state,
                     "signature": replay_spec.expected_signature.as_dict()},
        "diffs": {
            "state": not same_state,
            "signature": not same_signature,
            "code": not same_code,
        },
        "command": command,
        "exit_code": proc.returncode,
    }
