"""SigFlow P4-01/P4-03 -- staged diagnosis for build and run failures.

A single flat "failed" verdict hides whether the toolchain rejected the source
(build), the elaborator rejected the design (elaboration), the C++ compiler rejected
the generated model (cpp), or the simulation itself reported a problem (run). Each
stage has a different owner and a different recovery, so the backend classifies every
log into exactly one stage plus the diagnostics that justified it.

The rules are ordered and evidence-bearing: every classified diagnostic keeps the
matching line so a report can quote it.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

STAGE_BUILD = "build"
STAGE_ELABORATION = "elaboration"
STAGE_CPP = "cpp"
STAGE_RUN = "run"
STAGE_NONE = "none"

_CPP_RE = re.compile(r"(^|\s)(error:|fatal error:|undefined reference|cc1plus|\S+\.cpp:\d+)")
_MAKE_FAIL_RE = re.compile(r"make.*exited with \d+|\*\*\*.*Error \d+")
_VERILATOR_ERROR_RE = re.compile(r"%Error(?:-[A-Z]+)?:")
_UNSUPPORTED_RE = re.compile(r"%Error-UNSUPPORTED|%Error:[^\n]*Unsupported")
_SYNTAX_RE = re.compile(r"%Error:[^\n]*(syntax error|Cannot find file|Preprocessor|Parse error)")
_RUNTIME_RE = re.compile(r"%Error: (COMMAND_LINE|Exec|Verilated)|%Error-[A-Z]+:|Aborting\.\.\.")


@dataclass
class Diagnosis:
    stage: str
    diagnostics: list[str] = field(default_factory=list)
    detail: str = ""

    def as_dict(self) -> dict:
        return {"stage": self.stage, "diagnostics": self.diagnostics, "detail": self.detail}


def classify_build(text: str, exit_code: int | None, timed_out: bool = False) -> Diagnosis:
    """Classify a build log. Returns the earliest stage that produced an error."""
    if timed_out:
        return Diagnosis(STAGE_BUILD, ["build timed out"], "the build did not finish inside the budget")
    if exit_code == 0:
        return Diagnosis(STAGE_NONE, [], "build succeeded")

    lines = text.splitlines()
    cpp = [line.strip() for line in lines if _CPP_RE.search(line)]
    verilator_errors = [line.strip() for line in lines if _VERILATOR_ERROR_RE.search(line)]
    unsupported = [line.strip() for line in verilator_errors if _UNSUPPORTED_RE.search(line)]
    syntax = [line.strip() for line in verilator_errors if _SYNTAX_RE.search(line)]
    make_fail = [line.strip() for line in lines if _MAKE_FAIL_RE.search(line)]

    # A C++/link failure in the generated model is reported only after Verilator
    # produced output, so it is the later stage even though both appear in one log.
    if cpp and not syntax:
        return Diagnosis(STAGE_CPP, cpp[:8],
                         "the generated C++ model failed to compile or link")
    if unsupported or syntax:
        return Diagnosis(STAGE_ELABORATION, (unsupported + syntax)[:8],
                         "the elaborator rejected a construct or the source did not parse")
    if verilator_errors:
        return Diagnosis(STAGE_ELABORATION, verilator_errors[:8],
                         "Verilator reported an error while building the model")
    if cpp:
        return Diagnosis(STAGE_CPP, cpp[:8], "the generated C++ model failed to compile or link")
    if make_fail:
        return Diagnosis(STAGE_CPP, make_fail[:8],
                         "the generated makefile failed without a compiler diagnostic")
    return Diagnosis(STAGE_BUILD, lines[-8:], "the build failed without a recognised diagnostic")


def classify_run(text: str, exit_code: int | None, timed_out: bool = False) -> Diagnosis:
    """Classify a run log."""
    if timed_out:
        return Diagnosis(STAGE_RUN, ["run timed out"], "the simulation did not finish inside the budget")
    if exit_code == 0:
        return Diagnosis(STAGE_NONE, [], "run exited normally")

    runtime = [line.strip() for line in text.splitlines() if _RUNTIME_RE.search(line)]
    if runtime:
        return Diagnosis(STAGE_RUN, runtime[:8], "the simulation reported a runtime error")
    tail = [line.strip() for line in text.splitlines() if line.strip()][-8:]
    return Diagnosis(STAGE_RUN, tail, f"the process exited with code {exit_code}")


def summarize(diagnosis: Diagnosis) -> str:
    """One-line form for logs and result summaries."""
    if not diagnosis.diagnostics:
        return f"stage={diagnosis.stage}"
    return f"stage={diagnosis.stage}: {diagnosis.diagnostics[0][:200]}"
