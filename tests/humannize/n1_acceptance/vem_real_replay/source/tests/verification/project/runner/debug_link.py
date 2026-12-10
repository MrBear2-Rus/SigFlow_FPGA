#!/usr/bin/env python3
"""SigFlow P5-01 -- emit debug links for one attempt.

Reads an attempt's result.json plus its logs and writes `<attempt>/debug_links.json`:
for every failure, the obligation, source, instance, simulation tick (with unit), UVM
component/transaction and waveform region. This is the data source a debugger or the
Verification Center consumes; it never invents a field it cannot observe.

Usage:
  python tests/verification/project/runner/debug_link.py --attempt <attempt dir>
  python tests/verification/project/runner/debug_link.py --attempt <dir> --scenario <id>
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import debuglink  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--attempt", type=Path, required=True,
                        help="Attempt directory containing result.json")
    parser.add_argument("--scenario", default=None,
                        help="Only link this scenario id")
    parser.add_argument("--out", type=Path, default=None,
                        help="Output path (default: <attempt>/debug_links.json)")
    args = parser.parse_args()

    result_path = args.attempt / "result.json"
    if not result_path.is_file():
        parser.error(f"no result.json in {args.attempt}")
    result = json.loads(result_path.read_text(encoding="utf-8"))
    if args.scenario:
        result = dict(result)
        result["scenarios"] = [item for item in result.get("scenarios", [])
                               if item.get("id") == args.scenario]
        if not result["scenarios"]:
            parser.error(f"scenario {args.scenario!r} not found in the attempt")

    links = debuglink.links_from_result(result, REPO)
    out_path = args.out or (args.attempt / "debug_links.json")
    written = debuglink.write_links(links, out_path)
    print(json.dumps({
        "attempt": str(args.attempt).replace("\\", "/"),
        "links": len(links),
        "kinds": sorted({link.kind for link in links}),
        "confidence": sorted({link.confidence for link in links}),
        "output": written["path"],
    }, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
