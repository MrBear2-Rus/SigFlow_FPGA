#!/usr/bin/env python3
"""Hardened static PE32/PE32+ import-name, architecture, and export-table checker (stdlib only).

IMPORTANT BOUNDARIES:
- Performs static PE file parsing only; does NOT run the Windows loader or test runtime binding.
- Search order model: APPROXIMATE_APP_RUNTIME_SYSTEM32_NOT_FULL_WINDOWS_LOADER
  (binary_dir -> runtime_dir(s) -> extra_diagnostic_dir(s) -> system32).
  Does NOT simulate KnownDLLs, SafeDllSearchMode, SxS manifests, API-set redirection tables,
  forwarded-export target chains, or dynamic LoadLibrary/GetProcAddress calls.
- Tracks visited_normal and visited_delay INDEPENDENTLY so a DLL visited first on a delay-load
  branch never suppresses normal-load traversal of its transitive imports.
- Checks PE Machine architecture match against the root binary for every resolved non-system DLL.
- Checks non-ordinal imported symbol names against each resolved non-system DLL's Export Directory
  and reports exact coverage (forwarded exports and ordinal imports noted separately).

Exit codes:
  0 - All normal non-system imports resolve, match architecture, and pass export-name check.
  2 - One or more unresolved normal imports, architecture mismatches, or missing exported symbols.
  3 - Input error (missing target binary).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
from collections import deque
from pathlib import Path
from typing import Any

IMAGE_FILE_MACHINES = {
    0x014C: "x86",
    0x8664: "x64",
    0xAA64: "ARM64",
}

WIN_SYSTEM32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
SEARCH_ORDER_MODEL = "APPROXIMATE_APP_RUNTIME_SYSTEM32_NOT_FULL_WINDOWS_LOADER"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def is_api_set(dll_name: str) -> bool:
    low = dll_name.lower()
    return low.startswith("api-ms-win-") or low.startswith("ext-ms-win-")


class PEFile:
    """Minimal read-only PE32/PE32+ parser for headers, imports, delay imports, and exports."""

    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        self.machine = 0
        self.arch = "unknown"
        self.is_pe32_plus = False
        self.sections: list[tuple[int, int, int, int]] = []  # (va, vsize, raw_ptr, raw_size)
        self.data_dirs: list[tuple[int, int]] = []
        self._exports_cache: tuple[set[str], int, set[str]] | None = None
        self._parse_headers()

    def _parse_headers(self) -> None:
        if len(self.data) < 0x40 or self.data[:2] != b"MZ":
            raise ValueError(f"Not a PE file: {self.path}")
        pe_off = struct.unpack_from("<I", self.data, 0x3C)[0]
        if pe_off + 24 > len(self.data) or self.data[pe_off : pe_off + 4] != b"PE\x00\x00":
            raise ValueError(f"Invalid PE signature: {self.path}")
        (
            self.machine,
            num_sections,
            _timestamp,
            _sym_ptr,
            _num_syms,
            opt_hdr_size,
            _chars,
        ) = struct.unpack_from("<HHIIIHH", self.data, pe_off + 4)
        self.arch = IMAGE_FILE_MACHINES.get(self.machine, f"0x{self.machine:04X}")
        opt_off = pe_off + 24
        magic = struct.unpack_from("<H", self.data, opt_off)[0]
        if magic == 0x20B:
            self.is_pe32_plus = True
            num_dirs = struct.unpack_from("<I", self.data, opt_off + 108)[0]
            dd_off = opt_off + 112
        elif magic == 0x10B:
            self.is_pe32_plus = False
            num_dirs = struct.unpack_from("<I", self.data, opt_off + 92)[0]
            dd_off = opt_off + 96
        else:
            raise ValueError(f"Unknown PE optional header magic 0x{magic:04X}: {self.path}")
        self.data_dirs = [
            struct.unpack_from("<II", self.data, dd_off + i * 8) for i in range(min(num_dirs, 16))
        ]
        sec_off = opt_off + opt_hdr_size
        for i in range(num_sections):
            off = sec_off + i * 40
            if off + 40 > len(self.data):
                break
            vsize, va, raw_size, raw_ptr = struct.unpack_from("<IIII", self.data, off + 8)
            self.sections.append((va, vsize, raw_ptr, raw_size))

    def rva_to_off(self, rva: int) -> int | None:
        if rva == 0:
            return None
        for va, vsize, raw_ptr, raw_size in self.sections:
            span = max(vsize, raw_size)
            if va <= rva < va + span:
                off = raw_ptr + (rva - va)
                if 0 <= off < len(self.data):
                    return off
        return None

    def read_cstr_rva(self, rva: int) -> str | None:
        off = self.rva_to_off(rva)
        if off is None:
            return None
        end = self.data.find(b"\x00", off)
        if end == -1:
            return None
        return self.data[off:end].decode("ascii", errors="replace")

    def _read_thunk_symbols(self, thunk_rva: int) -> tuple[list[str], int]:
        named: list[str] = []
        ordinal_count = 0
        thunk_size = 8 if self.is_pe32_plus else 4
        thunk_fmt = "<Q" if self.is_pe32_plus else "<I"
        ord_flag = (1 << 63) if self.is_pe32_plus else (1 << 31)
        t_off = self.rva_to_off(thunk_rva)
        while t_off is not None and t_off + thunk_size <= len(self.data):
            val = struct.unpack_from(thunk_fmt, self.data, t_off)[0]
            if val == 0:
                break
            if val & ord_flag:
                ordinal_count += 1
            else:
                s_off = self.rva_to_off(val & 0x7FFFFFFF)
                if s_off is not None and s_off + 2 < len(self.data):
                    end = self.data.find(b"\x00", s_off + 2)
                    if end != -1:
                        named.append(self.data[s_off + 2 : end].decode("ascii", errors="replace"))
            t_off += thunk_size
        return named, ordinal_count

    def normal_import_entries(self) -> list[dict[str, Any]]:
        if len(self.data_dirs) <= 1:
            return []
        va, _size = self.data_dirs[1]
        off = self.rva_to_off(va)
        if off is None:
            return []
        entries: list[dict[str, Any]] = []
        while off + 20 <= len(self.data):
            orig_first, _ts, _fwd, name_rva, first_thunk = struct.unpack_from("<IIIII", self.data, off)
            if orig_first == 0 and name_rva == 0 and first_thunk == 0:
                break
            name = self.read_cstr_rva(name_rva)
            if name:
                named, ord_cnt = self._read_thunk_symbols(orig_first if orig_first else first_thunk)
                entries.append({"dll": name, "named_symbols": named, "ordinal_count": ord_cnt})
            off += 20
        return entries

    def delay_import_entries(self) -> list[dict[str, Any]]:
        if len(self.data_dirs) <= 13:
            return []
        va, _size = self.data_dirs[13]
        off = self.rva_to_off(va)
        if off is None:
            return []
        entries: list[dict[str, Any]] = []
        while off + 32 <= len(self.data):
            attrs, name_rva, _mod, _iat, int_rva, _biat, _uiat, _ts = struct.unpack_from("<IIIIIIII", self.data, off)
            if attrs == 0 and name_rva == 0:
                break
            if attrs & 1:
                name = self.read_cstr_rva(name_rva)
                if name:
                    named, ord_cnt = self._read_thunk_symbols(int_rva)
                    entries.append({"dll": name, "named_symbols": named, "ordinal_count": ord_cnt})
            off += 32
        return entries

    def export_info(self) -> tuple[set[str], int, set[str]]:
        """Returns (exported_names, num_functions, forwarded_export_names)."""
        if self._exports_cache is not None:
            return self._exports_cache
        if len(self.data_dirs) <= 0:
            self._exports_cache = (set(), 0, set())
            return self._exports_cache
        va, size = self.data_dirs[0]
        off = self.rva_to_off(va)
        if off is None or off + 40 > len(self.data):
            self._exports_cache = (set(), 0, set())
            return self._exports_cache
        _chars, _ts, _maj, _min, _name_rva, _base, num_funcs, num_names, eat_rva, names_rva, ord_rva = (
            struct.unpack_from("<IIHHIIIIIII", self.data, off)
        )
        n_off = self.rva_to_off(names_rva)
        o_off = self.rva_to_off(ord_rva)
        e_off = self.rva_to_off(eat_rva)
        exports: set[str] = set()
        forwarded: set[str] = set()
        if n_off is not None:
            for i in range(num_names):
                if n_off + i * 4 + 4 > len(self.data):
                    break
                sym_rva = struct.unpack_from("<I", self.data, n_off + i * 4)[0]
                sym = self.read_cstr_rva(sym_rva)
                if not sym:
                    continue
                exports.add(sym)
                if o_off is not None and e_off is not None and o_off + i * 2 + 2 <= len(self.data):
                    ord_idx = struct.unpack_from("<H", self.data, o_off + i * 2)[0]
                    if e_off + ord_idx * 4 + 4 <= len(self.data):
                        fn_rva = struct.unpack_from("<I", self.data, e_off + ord_idx * 4)[0]
                        if va <= fn_rva < va + size:
                            forwarded.add(sym)
        self._exports_cache = (exports, num_funcs, forwarded)
        return self._exports_cache


def find_candidates(dll_name: str, search_dirs: list[tuple[str, Path]], sha_cache: dict[str, str] | None = None) -> list[dict[str, str]]:
    found: list[dict[str, str]] = []
    for label, d in search_dirs:
        p = d / dll_name
        if p.exists() and p.is_file():
            key = str(p.resolve()).lower()
            if sha_cache is None:
                digest = sha256_file(p)
            else:
                if key not in sha_cache:
                    sha_cache[key] = sha256_file(p)
                digest = sha_cache[key]
            found.append({"source_label": label, "path": str(p), "sha256": digest})
    return found


def audit_binary(
    root_bin: Path,
    runtime_dirs: list[Path],
    extra_dirs: list[Path],
    system_dir: Path,
    pe_cache: dict[str, PEFile],
    sha_cache: dict[str, str],
) -> dict[str, Any]:
    def get_pe(p: Path) -> PEFile:
        key = str(p.resolve()).lower()
        if key not in pe_cache:
            pe_cache[key] = PEFile(p)
        return pe_cache[key]

    def get_sha(p: Path) -> str:
        key = str(p.resolve()).lower()
        if key not in sha_cache:
            sha_cache[key] = sha256_file(p)
        return sha_cache[key]

    search_dirs: list[tuple[str, Path]] = [("binary_dir", root_bin.parent)]
    for i, rd in enumerate(runtime_dirs):
        if rd.resolve() != root_bin.parent.resolve():
            search_dirs.append((f"runtime_dir_{i}", rd))
    for i, ed in enumerate(extra_dirs):
        search_dirs.append((f"extra_diagnostic_dir_{i}", ed))
    search_dirs.append(("system32", system_dir))

    root_pe = get_pe(root_bin)
    root_key = str(root_bin.resolve()).lower()

    # CRITICAL FIX: separate visited sets for normal vs delay branches!
    visited_normal: set[str] = {root_key}
    visited_delay: set[str] = set()

    # Queue entries: (file_path, chain_tuple, is_delay_branch)
    queue: deque[tuple[Path, tuple[str, ...], bool]] = deque([(root_bin, (root_bin.name,), False)])

    normal_resolved: dict[str, dict[str, Any]] = {}
    delay_resolved: dict[str, dict[str, Any]] = {}
    system_dlls: set[str] = set()
    api_sets: set[str] = set()
    conflicts: dict[str, list[dict[str, str]]] = {}
    arch_mismatches: list[dict[str, Any]] = []
    unresolved_normal: list[dict[str, Any]] = []
    unresolved_delay: list[dict[str, Any]] = []

    symbols_checked_normal = 0
    symbols_checked_delay = 0
    ordinal_imports_unchecked_normal = 0
    ordinal_imports_unchecked_delay = 0
    forwarded_exports_encountered = 0
    missing_normal_symbols: list[dict[str, Any]] = []
    missing_delay_symbols: list[dict[str, Any]] = []

    while queue:
        cur_path, chain, in_delay = queue.popleft()
        cur_pe = get_pe(cur_path)
        for kind, entries in (("normal", cur_pe.normal_import_entries()), ("delay", cur_pe.delay_import_entries())):
            is_delay = in_delay or (kind == "delay")
            for imp in entries:
                dll = imp["dll"]
                low = dll.lower()
                if is_api_set(dll):
                    api_sets.add(dll)
                    continue
                cands = find_candidates(dll, search_dirs, sha_cache)
                if not cands:
                    rec = {"dll": dll, "chain": list(chain) + [dll], "import_kind": kind}
                    if is_delay:
                        if rec not in unresolved_delay:
                            unresolved_delay.append(rec)
                    else:
                        if rec not in unresolved_normal:
                            unresolved_normal.append(rec)
                    continue

                if len(cands) > 1:
                    unique_shas = {c["sha256"] for c in cands}
                    if len(unique_shas) > 1 or low not in conflicts:
                        conflicts[dll] = cands

                chosen = cands[0]
                chosen_path = Path(chosen["path"])
                chosen_key = str(chosen_path.resolve()).lower()
                if chosen["source_label"] == "system32":
                    system_dlls.add(dll)
                    continue

                dep_pe = get_pe(chosen_path)
                # Architecture check
                if dep_pe.machine != root_pe.machine:
                    mm = {
                        "dll": dll,
                        "path": chosen["path"],
                        "root_arch": root_pe.arch,
                        "dep_arch": dep_pe.arch,
                        "is_delay": is_delay,
                        "chain": list(chain) + [dll],
                    }
                    if mm not in arch_mismatches:
                        arch_mismatches.append(mm)

                # Export-table symbol presence check
                named_syms = imp["named_symbols"]
                ord_cnt = imp["ordinal_count"]
                exports, _num_funcs, forwarded = dep_pe.export_info()
                if is_delay:
                    ordinal_imports_unchecked_delay += ord_cnt
                    symbols_checked_delay += len(named_syms)
                else:
                    ordinal_imports_unchecked_normal += ord_cnt
                    symbols_checked_normal += len(named_syms)
                for s in named_syms:
                    if s in forwarded:
                        forwarded_exports_encountered += 1
                    if s not in exports:
                        miss_rec = {
                            "importer": cur_path.name,
                            "dll": dll,
                            "symbol": s,
                            "is_delay": is_delay,
                            "chain": list(chain) + [dll],
                        }
                        if is_delay:
                            if miss_rec not in missing_delay_symbols:
                                missing_delay_symbols.append(miss_rec)
                        else:
                            if miss_rec not in missing_normal_symbols:
                                missing_normal_symbols.append(miss_rec)

                entry = {
                    "dll": dll,
                    "arch": dep_pe.arch,
                    "source_label": chosen["source_label"],
                    "resolved_path": chosen["path"],
                    "sha256": chosen["sha256"],
                    "first_chain": list(chain) + [dll],
                }
                bucket = delay_resolved if is_delay else normal_resolved
                if low not in bucket:
                    bucket[low] = entry

                # Separate visited state per branch kind!
                if is_delay:
                    if chosen_key not in visited_delay and chosen_key not in visited_normal:
                        visited_delay.add(chosen_key)
                        queue.append((chosen_path, chain + (dll,), True))
                else:
                    if chosen_key not in visited_normal:
                        visited_normal.add(chosen_key)
                        queue.append((chosen_path, chain + (dll,), False))

    def dedup(items: list[dict[str, Any]]) -> list[dict[str, Any]]:
        seen = set()
        out = []
        for it in items:
            k = (it["dll"].lower(), tuple(x.lower() for x in it["chain"]))
            if k not in seen:
                seen.add(k)
                out.append(it)
        return out

    unresolved_normal = dedup(unresolved_normal)
    unresolved_delay = dedup(unresolved_delay)
    diff_conflicts = {k: v for k, v in conflicts.items() if len({c["sha256"] for c in v}) > 1}
    extra_used = sorted(
        {v["dll"]: v for v in normal_resolved.values() if v["source_label"].startswith("extra_diagnostic_dir_")}.values(),
        key=lambda x: x["dll"].lower(),
    )
    normal_arch_mismatches = [m for m in arch_mismatches if not m["is_delay"]]

    return {
        "binary": str(root_bin),
        "arch": root_pe.arch,
        "sha256": get_sha(root_bin),
        "size": root_bin.stat().st_size,
        "resolved_non_system_normal_count": len(normal_resolved),
        "resolved_non_system_delay_count": len(delay_resolved),
        "system_dll_count": len(system_dlls),
        "api_set_count": len(api_sets),
        "resolved_non_system_normal": sorted(normal_resolved.values(), key=lambda x: x["dll"].lower()),
        "resolved_non_system_delay": sorted(delay_resolved.values(), key=lambda x: x["dll"].lower()),
        "resolved_from_extra_diagnostic_dir": extra_used,
        "system_dlls": sorted(system_dlls, key=str.lower),
        "api_sets": sorted(api_sets, key=str.lower),
        "same_name_conflicts_all": conflicts,
        "same_name_conflicts_diff_sha256": diff_conflicts,
        "arch_mismatches": arch_mismatches,
        "normal_arch_mismatch_count": len(normal_arch_mismatches),
        "symbol_coverage": {
            "symbols_checked_normal": symbols_checked_normal,
            "symbols_checked_delay": symbols_checked_delay,
            "ordinal_imports_unchecked_normal": ordinal_imports_unchecked_normal,
            "ordinal_imports_unchecked_delay": ordinal_imports_unchecked_delay,
            "forwarded_exports_encountered_not_followed": forwarded_exports_encountered,
            "missing_normal_symbols": missing_normal_symbols,
            "missing_delay_symbols": missing_delay_symbols,
        },
        "unresolved_normal": unresolved_normal,
        "unresolved_delay": unresolved_delay,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Hardened static PE import-name, arch, and export-table checker")
    ap.add_argument("--runtime-dir", action="append", default=[], help="Runtime DLL directory (repeatable)")
    ap.add_argument("--extra-search-dir", action="append", default=[], help="Diagnostic-only extra DLL search dir (repeatable)")
    ap.add_argument("--binary", action="append", required=True, help="Target PE executable or DLL (repeatable)")
    ap.add_argument("--system-dir", default=str(WIN_SYSTEM32), help="Windows System32 directory")
    ap.add_argument("--json-out", default=None, help="Optional JSON output path")
    args = ap.parse_args()

    runtime_dirs = [Path(d) for d in args.runtime_dir]
    extra_dirs = [Path(d) for d in args.extra_search_dir]
    system_dir = Path(args.system_dir)
    binaries = [Path(b) for b in args.binary]

    pe_cache: dict[str, PEFile] = {}
    sha_cache: dict[str, str] = {}
    results = []
    any_failure = False

    for b in binaries:
        if not b.exists():
            print(f"ERROR: binary not found: {b}", file=sys.stderr)
            return 3
        res = audit_binary(b, runtime_dirs, extra_dirs, system_dir, pe_cache, sha_cache)
        results.append(res)
        if res["unresolved_normal"] or res["normal_arch_mismatch_count"] > 0 or res["symbol_coverage"]["missing_normal_symbols"]:
            any_failure = True

    mode = "DIAGNOSTIC_WITH_EXTRA_DIR" if extra_dirs else "ISOLATED_NO_EXTRA_DIR"
    report = {
        "tool": "check_pe_import_names.py",
        "capability_scope": "STATIC_PE_IMPORT_NAME_ARCH_AND_EXPORT_TABLE_CHECK_ONLY",
        "search_order_model": SEARCH_ORDER_MODEL,
        "mode": mode,
        "runtime_dirs": [str(d) for d in runtime_dirs],
        "extra_search_dirs": [str(d) for d in extra_dirs],
        "system_dir": str(system_dir),
        "all_normal_static_checks_passed": not any_failure,
        "binaries": results,
    }

    if args.json_out:
        out_p = Path(args.json_out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(report, indent=2), encoding="utf-8")

    print(f"TOOL=check_pe_import_names.py MODE={mode}")
    print(f"SEARCH_ORDER_MODEL={SEARCH_ORDER_MODEL}")
    for res in results:
        bname = Path(res["binary"]).name
        sc = res["symbol_coverage"]
        print(
            f"BINARY={bname} arch={res['arch']} normal_non_sys={res['resolved_non_system_normal_count']} "
            f"delay_non_sys={res['resolved_non_system_delay_count']} sys={res['system_dll_count']} "
            f"unresolved_normal={len(res['unresolved_normal'])} unresolved_delay={len(res['unresolved_delay'])} "
            f"arch_mismatches={len(res['arch_mismatches'])} "
            f"syms_checked_norm={sc['symbols_checked_normal']} syms_miss_norm={len(sc['missing_normal_symbols'])} "
            f"ord_unchecked_norm={sc['ordinal_imports_unchecked_normal']} "
            f"diff_sha_conflicts={len(res['same_name_conflicts_diff_sha256'])}"
        )
        for u in res["unresolved_normal"]:
            print(f"  MISSING_NORMAL: {' -> '.join(u['chain'])}")
        for u in res["unresolved_delay"]:
            print(f"  MISSING_DELAY:  {' -> '.join(u['chain'])}")
        for m in res["arch_mismatches"]:
            print(f"  ARCH_MISMATCH: root={m['root_arch']} dep={m['dep_arch']} delay={m['is_delay']} chain={' -> '.join(m['chain'])}")
        for s in sc["missing_normal_symbols"]:
            print(f"  MISSING_SYMBOL_NORMAL: {s['dll']}!{s['symbol']} chain={' -> '.join(s['chain'])}")
        for e in res["resolved_from_extra_diagnostic_dir"]:
            print(f"  EXTRA_DIAGNOSTIC_USED: {e['dll']} <= {e['resolved_path']} (SHA256={e['sha256']})")

    if any_failure:
        print("RESULT=FAIL_STATIC_CHECK")
        return 2
    print("RESULT=OK_STATIC_NORMAL_CHECKS_PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
