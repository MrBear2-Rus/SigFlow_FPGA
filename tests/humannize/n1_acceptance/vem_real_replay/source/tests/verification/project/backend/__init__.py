"""SigFlow verification backend (P4).

Modules:
  toolchain -- single tool discovery point plus the fingerprint that can change a build
  cache     -- content-addressed build cache keyed on sources, flags and toolchain
  stages    -- staged diagnosis (build / elaboration / cpp / run) for failures

The existing entry points (runner/run_project.py, runner/run_fixture.py) delegate to
these modules; there is no second execution pipeline.
"""

from .cache import BuildCache, CacheEntry, CacheLookup, compute_key, file_digest_map, sha256_file
from .stages import (
    STAGE_BUILD,
    STAGE_CPP,
    STAGE_ELABORATION,
    STAGE_NONE,
    STAGE_RUN,
    Diagnosis,
    classify_build,
    classify_run,
    summarize,
)
from .toolchain import ToolIdentity, Toolchain, ToolchainError

__all__ = [
    "BuildCache",
    "CacheEntry",
    "CacheLookup",
    "Diagnosis",
    "STAGE_BUILD",
    "STAGE_CPP",
    "STAGE_ELABORATION",
    "STAGE_NONE",
    "STAGE_RUN",
    "ToolIdentity",
    "Toolchain",
    "ToolchainError",
    "classify_build",
    "classify_run",
    "compute_key",
    "file_digest_map",
    "sha256_file",
    "summarize",
]
