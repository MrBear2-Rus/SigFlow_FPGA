#!/usr/bin/env python3
"""SigFlow P4-05 -- replay a real attempt, or re-run a stored replay spec.

Two modes:

  --attempt <dir> --scenario <id>   derive a spec from an existing attempt and replay it
  --spec <file>                     replay a stored spec

A replay re-executes through the same project runner (no emulation), then compares the
normalised outcome: state plus failure signature. The toolchain lock is checked first,
so a replay on a different environment is reported as blocked instead of being mistaken
for a divergence.

Usage:
  python tests/verification/project/runner/replay.py \
      --attempt tests/verification/project/.artifacts/full_adder/<id> \
      --scenario sum_defect --cxx-flags "-O1 -Wa,-mbig-obj"
"""

from __future__ import annotations

import argparse
import json
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import replay  # noqa: E402
from backend.toolchain import Toolchain  # noqa: E402


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--attempt", type=Path, help="Existing attempt directory with result.json")
    parser.add_argument("--scenario", help="Scenario id inside that attempt")
    parser.add_argument("--spec", type=Path, help="Stored replay spec to execute")
    parser.add_argument("--cxx-flags", default="", help="Passed to the project runner")
    parser.add_argument("--out", type=Path, default=None,
                        help="Where to write the spec/result (default: <attempt>/replay)")
    parser.add_argument("--timeout", type=int, default=1800)
    args = parser.parse_args()

    if args.spec:
        document = json.loads(args.spec.read_text(encoding="utf-8"))
        spec = replay.ReplaySpec(
            case_id=document["case_id"], test_id=document["test_id"],
            uvm_test=document.get("uvm_test", ""), seed=document.get("seed"),
            config=document.get("config", {}),
            sources_digest=document["inputs"]["sources_digest"],
            cache_key=document["inputs"]["cache_key"],
            project_sha256=document["inputs"]["project_sha256"],
            toolchain=document["toolchain"],
            expected_state=document["expected"]["state"],
            expected_signature=replay.FailureSignature(**document["expected"]["signature"]),
            flags=document.get("flags", {}),
            evidence=document.get("evidence"),
        )
        out_dir = args.out or (args.spec.parent / "replay")
    else:
        if not args.attempt or not args.scenario:
            parser.error("either --spec, or --attempt with --scenario, is required")
        result_path = args.attempt / "result.json"
        if not result_path.is_file():
            parser.error(f"no result.json in {args.attempt}")
        result = json.loads(result_path.read_text(encoding="utf-8"))
        scenarios = [item for item in result.get("scenarios", [])
                     if item.get("id") == args.scenario]
        if not scenarios:
            parser.error(f"scenario {args.scenario!r} not found in {args.attempt}")
        spec = replay.spec_from_result(result, scenarios[0], REPO)
        out_dir = args.out or (args.attempt / "replay")

    out_dir.mkdir(parents=True, exist_ok=True)
    spec_path = out_dir / "replay_spec.json"
    spec_path.write_text(json.dumps(spec.as_dict(REPO), indent=2, ensure_ascii=False) + "\n",
                         encoding="utf-8")

    # The environment lock is checked before spending a build.
    toolchain = Toolchain.discover()
    locked, problems = replay.lock_matches(spec, {
        "verilator_version": toolchain.verilator.version,
        "verilator_sha256": toolchain.verilator.sha256,
        "cxx_version": toolchain.cxx.version,
        "uvm_revision": toolchain.uvm.version,
        "fingerprint_digest": toolchain.fingerprint_digest(),
    })
    if not locked:
        report = {
            "schema": "sigflow.replay-result.v1",
            "verdict": "blocked",
            "reason": "the toolchain does not match the replay lock",
            "problems": problems,
            "spec": str(spec_path).replace("\\", "/"),
            "checked_at_utc": iso_now(),
        }
        (out_dir / "replay_result.json").write_text(
            json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(json.dumps(report, indent=2))
        return 2

    outcome = replay.verify(
        spec, runner=ROOT / "runner" / "run_project.py",
        artifact_dir=out_dir / "attempt", repo=REPO,
        cxx_flags=args.cxx_flags, timeout_s=args.timeout,
    )
    result = {
        "schema": "sigflow.replay-result.v1",
        "verdict": outcome["verdict"],
        "reproduced": outcome["reproduced"],
        "spec": str(spec_path).replace("\\", "/"),
        "attempt": str(out_dir / "attempt").replace("\\", "/"),
        "expected": outcome.get("expected"),
        "observed": outcome.get("observed"),
        "diffs": outcome.get("diffs"),
        "command": outcome.get("command"),
        "checked_at_utc": iso_now(),
    }
    (out_dir / "replay_result.json").write_text(
        json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if outcome["reproduced"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
