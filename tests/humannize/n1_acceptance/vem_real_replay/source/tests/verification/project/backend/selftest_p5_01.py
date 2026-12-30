#!/usr/bin/env python3
"""P5-01 self-test: failure -> source/instance/time/transaction/waveform links.

Checks:

  1. every link validates against contracts/verification/v1/debug-link.schema.json;
  2. an assertion violation carries checker id, REQ, source file, instance and a
     tick with an explicit unit (a tick is never an evaluation count);
  3. a scoreboard mismatch carries the UVM component and the transaction counts;
  4. a waveform region is emitted only when the waveform exists, and completeness is
     reported instead of assumed;
  5. links from another revision are rejected on merge (no cross-revision painting);
  6. a failure with no parsed signature still produces a link marked `inferred`, so a
     report can never show "no link" for a real failure.

The test uses a synthetic attempt document plus, when available, a real one from the
P4 runs.
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import debuglink  # noqa: E402
from backend.selftest_p4_02 import load_schema, resolve_refs, structural_validate  # noqa: E402


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


RUN_LOG = """\
SF_INSTANCE role=dut index=0 name=dut_0 module=full_adder
SF_INSTANCE role=dut index=1 name=dut_1 module=full_adder
SF_ASSERT_REGISTRY assert_id=FA-01 req=FA-REQ-001 kind=SF_ASSERT_FUNCTIONAL instance=full_adder source=examples/full_adder/src/full_adder.v line=6
SF_ASSERT_REGISTRY assert_id=UA-01 req=UART-REQ-001 kind=SF_ASSERT_FUNCTIONAL instance=uart_link source=rtl/debug/sf_uart_link.sv line=34
SF_ASSERT_VIOLATION assert_id=FA-01 req=FA-REQ-001 instance=full_adder time=5000
SF_DIAG kind=mismatch scope=scoreboard detail=expected[a=1 b=0 cin=1 -> sum=0 cout=1] observed[a=1 b=0 cin=1 -> sum=1 cout=1]
SF_SCOREBOARD scope=uvm_test_top.env.sb_0 matched=7 mismatch=1 missing=0 duplicate=0 unexpected=0 reset=0 timeout=0 pass=0
SF_DIAG kind=uart_framing_error scope=uvm_test_top.env.agent_0.mon detail=raw=0x14a
UVM_ERROR /x/fa_pkg.sv(382) @ 10000: uvm_test_top.env.sb_0 [SF_SCOREBOARD] verification failed (mismatch=1)
"""


def synthetic_result(run_log: Path, wave: Path | None) -> dict:
    return {
        "schema": "sigflow.project-result.v1",
        "case_id": "full_adder",
        "attempt_id": "20261125T030540.463716Z-71b4fdbc",
        "project_sha256": "P" * 64,
        "tool": {"verilator_version": "5.052", "uvm_revision": "78c06547"},
        "toolchain": {"fingerprint_digest": "F" * 64},
        "seed": 7,
        "builds": [{"sources_sha256": {"/repo/examples/full_adder/src/full_adder.v": "A" * 64}}],
        "scenarios": [{
            "id": "sum_defect", "test": "fa_all_combos_test", "status": "FAIL",
            "expect": "verification_fail", "reasons": ["scoreboard_not_passing"],
            "run_log": str(run_log),
            "wave": str(wave) if wave else None,
            "wave_bytes": wave.stat().st_size if wave else 0,
            "timed_out": False,
        }],
    }


def main() -> int:
    print("P5-01 debug link self-test")
    work = Path(tempfile.mkdtemp(prefix="p5-01-"))
    log = work / "run_sum_defect.log"
    log.write_text(RUN_LOG, encoding="utf-8")
    wave = work / "wave_sum_defect.vcd"
    wave.write_text("$date today $end\n$enddefinitions $end\n#0\nb0 x\n", encoding="utf-8")

    result = synthetic_result(log, wave)
    links = debuglink.links_from_result(result, REPO)
    check(links, f"links were derived from the attempt ({len(links)} links)")

    kinds = {link.kind for link in links}
    check("sva_violation" in kinds, "an assertion violation produced a link")
    check("scoreboard_mismatch" in kinds, "a scoreboard mismatch produced a link")
    check("framing_error" in kinds, "a framing diagnostic produced a link")

    # ---- schema validation
    schema = resolve_refs(load_schema("debug-link.schema.json"), {})
    problems = []
    for link in links:
        errors = structural_validate(link.as_dict(), schema)
        if errors:
            problems.extend(errors)
    check(not problems, f"every link validates against the schema {problems[:2]}")

    # ---- assertion link content
    sva = next(link for link in links if link.kind == "sva_violation")
    check(sva.obligation["checker"] == "FA-01", "the assertion link names the checker id")
    check(sva.obligation["req_id"] == "FA-REQ-001", "the assertion link carries the REQ id")
    check(sva.obligation["source_file"].endswith("full_adder.v"),
          "the assertion link carries the source file from the registry")
    check(sva.obligation["source_line"] == 6,
          f"the assertion link carries the source line (got {sva.obligation['source_line']})")
    check(sva.obligation["source_hash"],
          "the assertion link carries a source digest so a stale source is visible")
    check(sva.design["instance"] == "full_adder", "the assertion link carries the design instance")
    check(sva.time["tick"] == 5000 and sva.time["unit"] == "ps",
          "the tick carries an explicit unit (never an evaluation count)")
    check(sva.wave["path"] and sva.wave["complete"], "the link points at a complete waveform")
    check(sva.wave["begin"] == 5000 and sva.wave["end"] == 5000,
          "the waveform region is anchored to the violation tick")
    check(sva.revision["attempt_id"] == result["attempt_id"], "the link is bound to its attempt")

    # ---- scoreboard link content
    board = next(link for link in links if link.kind == "scoreboard_mismatch")
    check(board.uvm["component"].startswith("uvm_test_top.env.sb_0"),
          "the scoreboard link carries the UVM component path")
    check(board.uvm["transaction_id"] and board.uvm["transaction_id"].startswith("txn_"),
          "the scoreboard link carries a transaction identity")
    check("expected[" in (board.uvm["transaction"] or "") and
          "observed[" in (board.uvm["transaction"] or ""),
          "the transaction carries the expected and observed values")
    check(board.obligation["checker"].startswith("uvm_test_top.env.sb_0"),
          "the scoreboard scope is the checker identity")
    check(board.design["instance"] == "dut_0" and board.design["module"] == "full_adder",
          "the scoreboard link is attributed to the design instance the tb published")

    # ---- waveform completeness is reported, not assumed
    no_wave = debuglink.links_from_result(synthetic_result(log, None), REPO)
    check(all(not link.wave["path"] for link in no_wave), "no waveform path is invented")
    check(all(link.wave["complete"] is False for link in no_wave),
          "a missing waveform is reported incomplete")

    # ---- cross-revision merge is rejected
    other = [dict(link.as_dict()) for link in links]
    other[0]["revision"] = {**other[0]["revision"], "attempt_id": "20260101T000000.000000Z-deadbeef"}
    kept, rejected = debuglink.merge([link.as_dict() for link in links] + other,
                                     expected_revision={"attempt_id": result["attempt_id"],
                                                        "project_sha256": result["project_sha256"]})
    check(rejected, "links from another attempt are rejected on merge")
    check(all(item["revision"]["attempt_id"] == result["attempt_id"] for item in kept),
          "only same-revision links survive the merge")

    # ---- an unparsed failure still gets an inferred link
    empty_log = work / "run_empty.log"
    empty_log.write_text("nothing useful here\n", encoding="utf-8")
    empty_result = synthetic_result(empty_log, None)
    empty_result["scenarios"][0]["reasons"] = ["unknown_failure_shape"]
    inferred = debuglink.links_from_result(empty_result, REPO)
    check(any(link.confidence == "inferred" for link in inferred),
          "a failure with no parsed signature is still linked, marked inferred")

    # ---- real attempt, when one exists
    real = sorted((ROOT / ".artifacts" / "full_adder").glob("*/result.json"))
    if real:
        document = json.loads(real[-1].read_text(encoding="utf-8"))
        real_links = debuglink.links_from_result(document, REPO)
        check(all(structural_validate(link.as_dict(), schema) == [] for link in real_links),
              f"real attempt links validate ({Path(real[-1]).parent.name}, {len(real_links)} links)")
        print(f"       real attempt: {Path(real[-1]).parent.name} -> {len(real_links)} links")
    else:
        print("  SKIP real attempt check: no full_adder attempt on disk")

    written = debuglink.write_links(links, work / "debug_links.json")
    check(Path(written["path"]).is_file(), "the links document is written")
    print(f"  work dir: {str(work).replace(chr(92), '/')}")
    print("P5-01 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
