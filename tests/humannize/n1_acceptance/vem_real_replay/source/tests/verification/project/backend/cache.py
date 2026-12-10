"""SigFlow P4-01 -- content-addressed build cache.

The cache key covers everything that can change a Verilator build result:

  * the content of every RTL/TB/package/property/interface source and every include
    directory file that the build reads (path + sha256, order-normalised);
  * the elaboration/compiler flags, the macro defines and the top module;
  * the toolchain fingerprint (Verilator version+sha256, C++ version, UVM revision+src
    digest, CXXFLAGS/MAKEFLAGS).

Consequences, by construction: editing the RTL, a TB file, a UVM include or a flag
produces a different key (miss); an identical input reproduces the key (hit). The
entry keeps the built Mdir plus a metadata record so a hit is auditable, and a hit is
never silent about which key answered.

A hit executes the cached binary in place; nothing is copied into the attempt, which
keeps large UVM models from multiplying on disk.
"""

from __future__ import annotations

import hashlib
import json
import shutil
from dataclasses import dataclass
from pathlib import Path

from .toolchain import Toolchain

CACHE_SCHEMA = "sigflow.build-cache.v1"


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def file_digest_map(paths: list[Path]) -> dict[str, str]:
    """Path-keyed content digests, independent of input order.

    Missing files are recorded explicitly instead of being skipped, so a deleted
    source cannot silently produce the same key as a build that never included it.
    """
    digests: dict[str, str] = {}
    for path in sorted({item.resolve() for item in paths}, key=lambda item: str(item).upper()):
        key = str(path).replace("\\", "/")
        digests[key] = sha256_file(path) if path.is_file() else "MISSING"
    return digests


def compute_key(
    *,
    toolchain: Toolchain,
    sources: list[Path],
    includes: list[Path],
    defines: list[str],
    flags: list[str],
    top_module: str,
    extra: dict | None = None,
) -> tuple[str, dict]:
    """Return (key, manifest). The manifest is stored with the entry and printed."""
    source_digests = file_digest_map(sources)
    included_files: list[Path] = []
    for directory in includes:
        if directory.is_dir():
            included_files.extend(sorted(item for item in directory.rglob("*") if item.is_file()))
    include_digests = file_digest_map(included_files)

    manifest = {
        "schema": CACHE_SCHEMA,
        "top_module": top_module,
        "sources": source_digests,
        "includes": include_digests,
        "defines": sorted(defines),
        "flags": sorted(flags),
        "toolchain": toolchain.fingerprint(),
        "toolchain_digest": toolchain.fingerprint_digest(),
        "extra": extra or {},
    }
    payload = json.dumps(manifest, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(payload.encode("utf-8")).hexdigest().upper(), manifest


@dataclass
class CacheEntry:
    key: str
    directory: Path
    manifest: dict


@dataclass
class CacheLookup:
    hit: bool
    key: str
    directory: Path | None
    executable: Path | None
    manifest: dict
    reason: str = ""


class BuildCache:
    def __init__(self, root: Path, *, enabled: bool = True):
        self.root = root
        self.enabled = enabled
        self.hits = 0
        self.misses = 0
        self.stores = 0

    # -- layout -------------------------------------------------------------
    def entry_dir(self, key: str) -> Path:
        return self.root / key[:2] / key

    def executable_for(self, directory: Path, top_module: str) -> Path:
        candidate = directory / f"V{top_module}"
        if (candidate.with_suffix(".exe")).is_file():
            return candidate.with_suffix(".exe")
        return candidate

    # -- operations ---------------------------------------------------------
    def lookup(self, key: str, manifest: dict, top_module: str) -> CacheLookup:
        if not self.enabled:
            self.misses += 1
            return CacheLookup(False, key, None, None, manifest, "cache disabled")
        directory = self.entry_dir(key)
        stored_manifest = directory / "manifest.json"
        executable = self.executable_for(directory, top_module)
        if not directory.is_dir() or not stored_manifest.is_file():
            self.misses += 1
            return CacheLookup(False, key, directory, None, manifest, "no entry for this key")
        if not executable.is_file():
            self.misses += 1
            return CacheLookup(False, key, directory, None, manifest,
                               "entry exists but has no executable (incomplete store)")
        try:
            existing = json.loads(stored_manifest.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.misses += 1
            return CacheLookup(False, key, directory, None, manifest, "entry manifest unreadable")
        if existing.get("schema") != CACHE_SCHEMA:
            self.misses += 1
            return CacheLookup(False, key, directory, None, manifest,
                               f"entry schema {existing.get('schema')} is not {CACHE_SCHEMA}")
        self.hits += 1
        return CacheLookup(True, key, directory, executable, existing, "key matched")

    def store(self, key: str, manifest: dict, built_dir: Path, top_module: str, *, extra: dict | None = None) -> CacheEntry:
        """Copy a completed build into the cache. A partial copy is removed."""
        directory = self.entry_dir(key)
        staging = directory.with_name(directory.name + ".staging")
        for target in (staging, directory):
            if target.exists():
                shutil.rmtree(target, ignore_errors=True)
        staging.parent.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copytree(built_dir, staging)
            record = dict(manifest)
            record["built_from"] = str(built_dir).replace("\\", "/")
            record["executable"] = self.executable_for(staging, top_module).name
            if extra:
                record["extra"] = {**record.get("extra", {}), **extra}
            (staging / "manifest.json").write_text(
                json.dumps(record, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            staging.replace(directory)
            self.stores += 1
        except OSError:
            shutil.rmtree(staging, ignore_errors=True)
            raise
        return CacheEntry(key, directory, manifest)

    def stats(self) -> dict:
        return {
            "root": str(self.root).replace("\\", "/"),
            "enabled": self.enabled,
            "hits": self.hits,
            "misses": self.misses,
            "stores": self.stores,
        }
