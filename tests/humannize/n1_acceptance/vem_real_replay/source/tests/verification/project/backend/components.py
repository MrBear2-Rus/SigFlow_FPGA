"""SigFlow P5-05 -- component discovery, version resolution and dependency diagnostics.

The registry is the single discovery point. This module answers the questions an
integrator asks:

  * which components exist, and what does each one provide?
  * does an instance's declared component exist, and at which version?
  * do the dependency constraints resolve, and is a conflict reported with both sides?
  * does a component stay out of the platform core (no protocol semantics leak)?

Nothing here edits the platform: a component is files plus registry metadata.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path


class ComponentError(RuntimeError):
    """A registry or dependency problem that must be reported, not silently tolerated."""


@dataclass
class Depend:
    name: str
    constraint: str

    def satisfied_by(self, version: str) -> bool:
        """Supported constraints: exact `1.2.3`, caret `^1.2.3`, tilde `~1.2.3`, `*`.

        Caret follows semver: compatible within the leftmost non-zero component, so
        `^1.0.0` accepts 1.4.2 and rejects 2.0.0. A constraint we cannot parse is
        reported as unsatisfied rather than silently accepted.
        """
        if self.constraint in ("*", ""):
            return True
        try:
            actual = _semver(version)
        except ValueError:
            return False
        if self.constraint.startswith("^"):
            try:
                wanted = _semver(self.constraint[1:])
            except ValueError:
                return False
            if actual < wanted:
                return False
            if wanted[0] > 0:
                return actual[0] == wanted[0]
            if wanted[1] > 0:
                return actual[:2] == wanted[:2]
            return actual == wanted
        if self.constraint.startswith("~"):
            try:
                wanted = _semver(self.constraint[1:])
            except ValueError:
                return False
            return actual >= wanted and actual[:2] == wanted[:2]
        return version == self.constraint


def _semver(text: str) -> tuple[int, int, int]:
    parts = re.findall(r"\d+", text)
    if not parts:
        raise ValueError(f"not a version: {text!r}")
    numbers = [int(item) for item in parts[:3]]
    while len(numbers) < 3:
        numbers.append(0)
    return (numbers[0], numbers[1], numbers[2])


@dataclass
class Component:
    name: str
    version: str
    kind: str
    path: str
    files: list[str] = field(default_factory=list)
    dependencies: dict[str, str] = field(default_factory=dict)
    provides: list[str] = field(default_factory=list)
    instances: list[str] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {"name": self.name, "version": self.version, "kind": self.kind,
                "path": self.path, "files": self.files,
                "depends_on": self.dependencies, "provides": self.provides,
                "instances": self.instances}


@dataclass
class Registry:
    root: Path
    document: dict
    platform: Component
    components: dict[str, Component]

    # -- loading ------------------------------------------------------------
    @classmethod
    def load(cls, registry_path: Path) -> "Registry":
        document = json.loads(registry_path.read_text(encoding="utf-8"))
        platform_doc = document["platform"]
        platform = Component(
            name=platform_doc["name"], version=platform_doc["version"],
            kind=platform_doc.get("kind", "platform"), path=platform_doc["path"],
            files=platform_doc.get("files", []),
            dependencies=platform_doc.get("depends_on", {}),
            provides=platform_doc.get("provides", []))
        components: dict[str, Component] = {}
        for entry in document.get("components", []):
            components[entry["name"]] = Component(
                name=entry["name"], version=entry["version"],
                kind=entry.get("kind", "protocol"), path=entry["path"],
                files=entry.get("files", []),
                dependencies=entry.get("depends_on", {}),
                provides=entry.get("provides", []),
                instances=entry.get("instances", []))
        # Registry paths are repository-relative, so the resolution root is the repo.
        repo_root = registry_path.parents[4] if len(registry_path.parents) > 4 else registry_path.parent
        return cls(root=repo_root, document=document,
                   platform=platform, components=components)

    # -- queries ------------------------------------------------------------
    def get(self, name: str) -> Component:
        if name == self.platform.name:
            return self.platform
        if name not in self.components:
            known = ", ".join(sorted(self.components))
            raise ComponentError(f"unknown component '{name}' (known: {known})")
        return self.components[name]

    def instances(self) -> list[dict]:
        return list(self.document.get("instances", []))

    def instance_for(self, case_id: str) -> dict:
        for entry in self.instances():
            if entry["case_id"] == case_id:
                return entry
        raise ComponentError(f"no instance registered for case '{case_id}'")

    # -- validation ---------------------------------------------------------
    def validate(self) -> list[str]:
        """Return problems; an empty list means the registry is coherent."""
        problems: list[str] = []
        known = {self.platform.name: self.platform.version,
                 **{name: component.version for name, component in self.components.items()},
                 **self.document.get("externals", {})}

        for component in self.components.values():
            if component.version.count(".") != 2:
                problems.append(f"{component.name}: version '{component.version}' is not semver")
            for name, constraint in component.dependencies.items():
                if name not in known:
                    problems.append(f"{component.name}: depends on unknown '{name}'")
                    continue
                if not Depend(name, constraint).satisfied_by(known[name]):
                    problems.append(f"{component.name}: requires {name} {constraint} "
                                    f"but {known[name]} is present")
            for file_name in component.files:
                if not (self.root / component.path / file_name).is_file():
                    problems.append(f"{component.name}: listed file missing: "
                                    f"{component.path}/{file_name}")

        for entry in self.instances():
            case_id = entry.get("case_id", "")
            if entry.get("component") not in known:
                problems.append(f"instance {case_id}: unknown component "
                                f"'{entry.get('component')}'")
            project = self.root / entry.get("project", "")
            if not project.is_file():
                problems.append(f"instance {case_id}: project document missing: {entry.get('project')}")
            else:
                document = json.loads(project.read_text(encoding="utf-8"))
                packages = document.get("verification", {}).get("packages", [])
                component = self.components.get(entry.get("component", ""))
                if component:
                    expected = f"/{component.path.split('tests/verification/project/')[-1]}/"
                    if not any(expected in item.replace("\\", "/") for item in packages):
                        problems.append(f"instance {case_id}: project does not reference "
                                        f"component path {component.path}")
        return problems

    # -- core-cleanliness ---------------------------------------------------
    def core_leaks(self, core_paths: list[Path]) -> list[str]:
        """Protocol names that appear in the platform core code."""
        names = [component.name for component in self.components.values()]
        patterns = [re.compile(rf"\b{re.escape(name)}\b", re.IGNORECASE) for name in names]
        leaks: list[str] = []
        for path in core_paths:
            if not path.exists():
                continue
            # Self-tests deliberately contain instance fixtures; they are tests of the
            # core, not the core, so they are not evidence of a dependency.
            files = [path] if path.is_file() else sorted(
                item for item in path.rglob("*")
                if item.suffix in (".py", ".sv", ".json") and not item.name.startswith("selftest_"))
            for file_path in files:
                for number, line in enumerate(
                        file_path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                    stripped = line.strip()
                    if stripped.startswith(("#", "//", "*", "'''", '"""')):
                        continue
                    for pattern in patterns:
                        if pattern.search(line):
                            leaks.append(f"{file_path}:{number}: {stripped[:100]}")
                            break
        return leaks


def conflict_message(registry: Registry, component: str, required: str) -> str | None:
    """A human-readable conflict for the case an integrator hits most often."""
    entry = registry.get(component)
    if Depend(component, required).satisfied_by(entry.version):
        return None
    dependents = [item.name for item in registry.components.values()
                  if item.dependencies.get(component)]
    return (f"version conflict: {component} {required} requested, {entry.version} installed"
            + (f" (covered by {', '.join(dependents)})" if dependents else ""))
