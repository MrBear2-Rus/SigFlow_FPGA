"""SigFlow P4-01 -- unified toolchain discovery and fingerprinting.

One place resolves every external tool the verification backend uses, and one
fingerprint captures exactly what can change a build result. The cache key, the
attempt record and the replay spec all consume the same object, so a build cannot be
keyed on one thing and reported with another.

Nothing here spawns a build: discovery only resolves paths and queries versions.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import subprocess
from dataclasses import dataclass, field, asdict
from pathlib import Path


class ToolchainError(RuntimeError):
    """A required tool or environment entry is missing or unusable."""


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def _first_match(text: str, pattern: str) -> str | None:
    match = re.search(pattern, text)
    return match.group(1).strip() if match else None


def _run_capture(command: list[str], timeout: int = 60) -> tuple[int, str]:
    try:
        proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, errors="replace", timeout=timeout)
        return proc.returncode, proc.stdout
    except (OSError, subprocess.SubprocessError) as exc:
        return -1, f"{type(exc).__name__}: {exc}"


@dataclass(frozen=True)
class ToolIdentity:
    """A resolved tool plus the evidence used to identify its version."""

    name: str
    path: str
    version: str
    sha256: str | None = None
    source: str = "environment"

    def as_dict(self) -> dict:
        return asdict(self)


@dataclass
class Toolchain:
    """Every tool a verification build or run depends on."""

    verilator: ToolIdentity
    cxx: ToolIdentity
    uvm: ToolIdentity
    uvm_root: str
    verilator_root: str
    python: ToolIdentity
    make: ToolIdentity | None = None
    extras: dict = field(default_factory=dict)
    warnings: list[str] = field(default_factory=list)

    # -- construction -------------------------------------------------------
    @classmethod
    def discover(cls, env: dict[str, str] | None = None, *, verify_versions: bool = True) -> "Toolchain":
        env = dict(os.environ if env is None else env)
        warnings: list[str] = []

        verilator_bin = env.get("SIGFLOW_VERILATOR_BIN", "")
        verilator_root = env.get("SIGFLOW_VERILATOR_ROOT", "")
        uvm_src = env.get("SIGFLOW_UVM_SRC", "")
        missing = [name for name, value in (
            ("SIGFLOW_VERILATOR_BIN", verilator_bin),
            ("SIGFLOW_VERILATOR_ROOT", verilator_root),
            ("SIGFLOW_UVM_SRC", uvm_src),
        ) if not value]
        if missing:
            raise ToolchainError(f"missing environment: {', '.join(missing)}")

        verilator_path = Path(verilator_bin)
        if not verilator_path.is_file():
            raise ToolchainError(f"SIGFLOW_VERILATOR_BIN is not a file: {verilator_bin}")

        version = "unknown"
        if verify_versions:
            code, output = _run_capture([str(verilator_path), "--version"])
            if code == 0:
                version = _first_match(output, r"Verilator\s+([0-9][^\s]*)") or output.strip().splitlines()[0]
            else:
                warnings.append(f"verilator --version failed (exit {code})")

        cxx_name = env.get("CXX", "g++")
        cxx_path = shutil.which(cxx_name) or cxx_name
        cxx_version = "unknown"
        if verify_versions:
            code, output = _run_capture([cxx_path, "--version"])
            if code == 0:
                cxx_version = (output.strip().splitlines() or ["unknown"])[0]
            else:
                warnings.append(f"{cxx_name} --version failed (exit {code})")

        make_path = shutil.which(env.get("MAKE", "make")) or None

        # The UVM library is content-addressed by revision plus source-tree digest:
        # SIGFLOW_UVM_SRC is the include root the compiler reads, and the revision
        # comes from the enclosing git repository when one is present.
        uvm_root = Path(uvm_src)
        uvm_version = cls._uvm_revision(uvm_root)
        uvm_sha = cls._tree_digest(uvm_root) if uvm_root.is_dir() else None
        if uvm_sha is None:
            warnings.append("UVM src directory not found; blank UVM digest")
        if uvm_version == "unpinned":
            warnings.append("UVM revision unpinned (no git HEAD or COMMIT file)")

        return cls(
            verilator=ToolIdentity("verilator", str(verilator_path), version, _sha256_file(verilator_path)),
            cxx=ToolIdentity("cxx", cxx_path, cxx_version),
            uvm=ToolIdentity("uvm", str(uvm_root), uvm_version, uvm_sha, "tree"),
            uvm_root=str(uvm_root),
            verilator_root=str(Path(verilator_root)),
            python=ToolIdentity("python", os.sys.executable,
                                f"{os.sys.version_info.major}.{os.sys.version_info.minor}.{os.sys.version_info.micro}"),
            make=ToolIdentity("make", make_path, "unknown") if make_path else None,
            extras={"cxxflags": env.get("CXXFLAGS", ""), "makeflags": env.get("MAKEFLAGS", "")},
            warnings=warnings,
        )

    @staticmethod
    def _uvm_revision(root: Path) -> str:
        """Revision of the library: git HEAD of an enclosing repo, else a marker file."""
        for candidate in [root, *list(root.parents)[:4]]:
            if (candidate / ".git").exists():
                code, output = _run_capture(["git", "-C", str(candidate), "rev-parse", "HEAD"], timeout=30)
                if code == 0 and output.strip():
                    return output.strip()[:64]
                break
        for candidate in (root, *list(root.parents)[:2]):
            for name in ("COMMIT", "VERSION", ".git-revision"):
                marker = candidate / name
                if marker.is_file():
                    return marker.read_text(encoding="utf-8", errors="replace").strip()[:64]
        return "unpinned"

    @staticmethod
    def _tree_digest(directory: Path) -> str:
        """Order-independent digest over (relative path, content) of a tree."""
        digest = hashlib.sha256()
        for path in sorted(directory.rglob("*")):
            if not path.is_file():
                continue
            digest.update(str(path.relative_to(directory)).replace("\\", "/").encode("utf-8"))
            digest.update(b"\0")
            digest.update(_sha256_file(path).encode("ascii"))
            digest.update(b"\0")
        return digest.hexdigest().upper()

    # -- fingerprint --------------------------------------------------------
    def fingerprint(self) -> dict:
        """The part of the environment that can change a build result."""
        return {
            "verilator": {"version": self.verilator.version, "sha256": self.verilator.sha256},
            "cxx": {"path": self.cxx.path, "version": self.cxx.version},
            "uvm": {"revision": self.uvm.version, "src_sha256": self.uvm.sha256},
            "flags": {
                "cxxflags": self.extras.get("cxxflags", ""),
                "makeflags": self.extras.get("makeflags", ""),
            },
        }

    def fingerprint_digest(self) -> str:
        payload = json.dumps(self.fingerprint(), sort_keys=True, separators=(",", ":"))
        return hashlib.sha256(payload.encode("utf-8")).hexdigest().upper()

    def as_dict(self) -> dict:
        return {
            "verilator": self.verilator.as_dict(),
            "cxx": self.cxx.as_dict(),
            "uvm": self.uvm.as_dict(),
            "python": self.python.as_dict(),
            "make": self.make.as_dict() if self.make else None,
            "verilator_root": self.verilator_root,
            "uvm_root": self.uvm_root,
            "extras": self.extras,
            "fingerprint": self.fingerprint(),
            "fingerprint_digest": self.fingerprint_digest(),
            "warnings": self.warnings,
        }


def main() -> int:
    """Print the discovered toolchain as JSON (useful for CI logs and debugging)."""
    import sys

    try:
        chain = Toolchain.discover()
    except ToolchainError as exc:
        print(json.dumps({"ok": False, "error": str(exc)}, indent=2))
        return 2
    print(json.dumps({"ok": True, "toolchain": chain.as_dict()}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
