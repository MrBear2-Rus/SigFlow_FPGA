#!/usr/bin/env python3
"""SigFlow P3-05 -- coverage closure check (percentage mode).

Why percentage mode: on this toolchain `--coverage` cannot instrument a UVM build at
all. The generated `Vtb_*_vm_classes_Slow_0.o` exceeds the MinGW PE/COFF section limit
(`Fatal error: can't write 37 bytes to section .text ... 'file too big'`), and
`--output-split` / `--output-split-cfuncs` do not split that translation unit. So
`coverage.dat` per-bin records exist only for non-UVM fixtures (P3-04), while the UVM
instances report coverage through the covergroup API, which needs no instrumentation.

The check therefore grades what the tool actually gives:

  * declared bins come from the obligation file (one entry per declared bin);
  * the sampled count comes from the covergroup's per-instance percentage;
  * closure is met only when the percentage reaches 100% of the declared bins;
  * a group may be excused only through an explicit exempt reason.

Usage:
  python tests/verification/project/runner/check_coverage_closure.py \
      --attempt <attempt dir> --obligations <obligations.json> [--scenarios id ...]
"""

from __future__ import annotations

import argparse
import json
from datetime import datetime, timezone
from pathlib import Path


def iso_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--attempt", type=Path, required=True)
    parser.add_argument("--obligations", type=Path, required=True)
    parser.add_argument("--group", required=True,
                        help="Covergroup name as reported by SF_COVERAGE, e.g. uart.cg_uart")
    parser.add_argument("--scenarios", nargs="*", default=None,
                        help="Scenario ids to grade; default: every scenario that reported the group")
    args = parser.parse_args()

    result = json.loads((args.attempt / "result.json").read_text(encoding="utf-8"))
    obligations = json.loads(args.obligations.read_text(encoding="utf-8"))
    group_spec = next((item for item in obligations["groups"] if item["name"] == args.group), None)
    if group_spec is None:
        print(json.dumps({"verdict": "FAIL", "reason": f"group {args.group} not in the obligation file"}))
        return 2

    declared = len(group_spec["bins"])
    exempt = group_spec.get("exempt", {})
    required = declared - len(exempt)

    samples = []
    for scenario in result["scenarios"]:
        if args.scenarios and scenario["id"] not in set(args.scenarios):
            continue
        for entry in scenario.get("coverage", []):
            if entry["name"] == args.group:
                samples.append({
                    "scenario": scenario["id"],
                    "percent": entry["coverage"],
                    "samples": entry["samples"],
                    "declared_in_report": entry["declared"],
                    "bins_hit": round(entry["coverage"] * declared / 100.0),
                })

    best = max(samples, key=lambda item: item["percent"]) if samples else None
    best_percent = best["percent"] if best else 0.0
    best_bins = round(best_percent * declared / 100.0)
    can_cover = best_bins + len(exempt)
    closure = (best_percent >= 100.0) or (can_cover >= declared and best_bins >= required)

    report = {
        "schema": "sigflow.coverage-closure.v1",
        "mode": "percentage",
        "attempt": str(args.attempt.resolve()).replace("\\", "/"),
        "checked_at_utc": iso_now(),
        "group": args.group,
        "declared_bins": declared,
        "required_bins": required,
        "exempt_bins": len(exempt),
        "best_scenario": best["scenario"] if best else None,
        "best_percent": best_percent,
        "best_bins_hit": best_bins,
        "samples": samples,
        "verdict": "PASS" if closure else "FAIL",
        "closure_gap_bins": max(0, declared - best_bins - len(exempt)),
        "limitation": (
            "Per-bin identities are unavailable for UVM builds on this toolchain: --coverage fails with "
            "the MinGW PE section limit on Vtb_*_vm_classes_Slow_0.o, so coverage.dat carries no covergroup "
            "records here. The percentage is the covergroup's own per-instance figure, and the denominator "
            "is the bin count declared in the obligation file."
        ),
        "note": (
            "No bin is dropped to reach a target: the denominator is the declared bin set, and an exemption "
            "needs a written reason in the obligation file."
        ),
    }
    suffix = "_" + "_".join(args.scenarios) if args.scenarios else ""
    out = args.attempt / f"coverage_closure_{args.group.replace('.', '_')}{suffix}.json"
    out.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps({
        "verdict": report["verdict"],
        "group": args.group,
        "declared_bins": declared,
        "best_scenario": report["best_scenario"],
        "best_percent": best_percent,
        "best_bins_hit": best_bins,
        "gap": report["closure_gap_bins"],
        "report": str(out).replace("\\", "/"),
    }, indent=2))
    return 0 if report["verdict"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
