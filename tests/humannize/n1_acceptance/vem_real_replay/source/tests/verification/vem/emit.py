#!/usr/bin/env python3
"""SigFlow P6-01 -- emit VEM documents for the product gateway.

The gateway already serves artifacts (`GET /api/v1/artifacts/...`) with a bearer token,
a revision and a sha256. Instead of adding a second transport, the VEM writes its
documents plus a manifest, and the host registers them as artifacts: the agent then reads
them through the same authorized route as every other artifact.

Documents:
  view-model.json   what the Verification Center renders (projects, runs, coverage, links)
  problems.json     the problem list with evidence ids (P6-01)
  analysis.json     candidate causes with probes and label checks (P6-02)

Usage:
  python tests/verification/vem/emit.py [--out <dir>] [--project <case>]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
VERIFICATION = HERE.parent                       # tests/verification
PROJECT_ROOT = VERIFICATION / "project"          # holds backend/ and projects/
REPO = VERIFICATION.parent.parent
sys.path.insert(0, str(VERIFICATION))
sys.path.insert(0, str(PROJECT_ROOT))

from backend import viewmodel  # noqa: E402
from vem.analyze import Analyzer  # noqa: E402
from vem.store import VemStore  # noqa: E402
from vem.tools import Vem  # noqa: E402

ARTIFACTS = PROJECT_ROOT / ".artifacts"
DEFAULT_OUT = ARTIFACTS / "vem"

DOCUMENTS = (
    ("view-model.json", "sigflow.verification-center.v1", "verification-view-model"),
    ("problems.json", "sigflow.problems.v1", "verification-problems"),
    ("analysis.json", "sigflow.analysis-set.v1", "verification-analysis"),
)


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--project", action="append", default=None,
                        help="Only these cases (default: every project)")
    args = parser.parse_args()

    out_dir = args.out if args.out.is_absolute() else (REPO / args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    model = viewmodel.build_view_model()
    if args.project:
        wanted = set(args.project)
        model["projects"] = [item for item in model["projects"] if item["case_id"] in wanted]
        model["runs"] = [item for item in model["runs"] if item["case_id"] in wanted]
    case_ids = [item["case_id"] for item in model["projects"]]

    vem = Vem(PROJECT_ROOT, ARTIFACTS)
    vem.open_session("emit", role="ui",
                     capabilities={"read:projects", "read:tests", "read:runs", "read:logs",
                                   "read:wave", "read:coverage", "read:problems"})
    store = VemStore(PROJECT_ROOT, ARTIFACTS)
    analyzer = Analyzer(vem, store)

    problems: list[dict] = []
    analyses: list[dict] = []
    for case_id in case_ids:
        try:
            for problem in vem.collect_problems(case_id):
                problems.append(problem.as_dict())
        except Exception as error:                      # no attempt on disk yet
            problems.append({"case_id": case_id, "error": str(error)})
        try:
            for analysis in analyzer.analyze_project(case_id):
                analyses.append(analysis.as_dict())
        except Exception as error:
            analyses.append({"case_id": case_id, "error": str(error)})

    documents = {
        "view-model.json": model,
        "problems.json": {"schema": "sigflow.problems.v1",
                          "generated_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
                          "count": len(problems), "problems": problems},
        "analysis.json": {"schema": "sigflow.analysis-set.v1",
                          "generated_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
                          "count": len(analyses), "analyses": analyses},
    }

    manifest = {
        "schema": "sigflow.vem-manifest.v1",
        "generated_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "project_id": ",".join(case_ids),
        # the revision the documents were built from: a stale document must be visible
        "revision": (store.latest_attempt(case_ids[0]).attempt_id if case_ids
                     and store.attempts(case_ids[0]) else ""),
        "documents": [],
    }
    for name, schema, role in DOCUMENTS:
        path = out_dir / name
        path.write_text(json.dumps(documents[name], indent=2, ensure_ascii=False) + "\n",
                        encoding="utf-8")
        manifest["documents"].append({
            "name": name,
            "schema": schema,
            "role": role,
            "sha256": digest(path),
            "bytes": path.stat().st_size,
            # the gateway registers a path; keep it absolute so the host needs no base
            "path": str(path),
        })

    manifest_path = out_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
                             encoding="utf-8")
    print(json.dumps({"manifest": str(manifest_path).replace("\\", "/"),
                      "documents": len(manifest["documents"]),
                      "problems": len(problems),
                      "analyses": len(analyses),
                      "project_id": manifest["project_id"]}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
