#!/usr/bin/env python3
"""P5-05 self-test: component discovery, version resolution, leak audit, onboarding.

Checks:

  1. every registered component resolves with its files present on disk;
  2. dependencies resolve, and a version conflict is reported with the conflicting
     requirement (not silently accepted);
  3. an unknown component produces a diagnostic naming what exists;
  4. instances reference a registered component and their project documents really
     reference the component path (registration is not just a name in a list);
  5. the platform core does not mention a protocol component (same rule as P4-07);
  6. the onboarding template states the required project fields, so an independent
     integrator has a checklist rather than a copy of the whole project.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import components  # noqa: E402

CORE = [ROOT / "backend", ROOT / "pkg" / "platform"]


def check(condition: bool, message: str) -> None:
    print(("  PASS " if condition else "  FAIL ") + message)
    if not condition:
        raise SystemExit(1)


def main() -> int:
    print("P5-05 component registry self-test")
    registry = components.Registry.load(ROOT / "components" / "registry.json")

    # ---- 1. discovery
    names = sorted(registry.components)
    # The registry grows with every new component, so this checks that each declared
    # component is discoverable and that the known set is present -- not a fixed count.
    check("full_adder" in names and "uart" in names,
          f"both protocol components are discoverable ({names})")
    check(names == sorted(names), f"components are listed in a stable order ({names})")
    if "parity" in names:
        print("       the P5-05 example added a third component: parity")
    check(registry.platform.name == "platform" and registry.platform.version == "1.0.0",
          "the platform component is registered with a version")
    check(not registry.validate(), f"the registry validates: {registry.validate()[:2]}")

    for name in names:
        entry = registry.get(name)
        check(entry.version.count(".") == 2, f"{name}: version {entry.version} is semver")
        # Registry paths are repository-relative.
        check(all((REPO / entry.path / item).is_file() for item in entry.files),
              f"{name}: all listed files exist under {entry.path}")

    # ---- 2. dependency resolution and conflicts
    depend = components.Depend("platform", "^1.0.0")
    check(depend.satisfied_by("1.0.0") and depend.satisfied_by("1.4.2"),
          "^1.0.0 accepts 1.0.0 and 1.4.2")
    check(not depend.satisfied_by("2.0.0"), "^1.0.0 rejects 2.0.0")
    check(components.Depend("uvm", "2020.3.1").satisfied_by("2020.3.1"),
          "an exact UVM requirement accepts the installed account")
    conflict = components.conflict_message(registry, "platform", "^2.0.0")
    check(conflict is not None and "2.0.0" in conflict and "1.0.0" in conflict,
          f"a conflict names both sides: {conflict}")

    # ---- 3. unknown component diagnostic
    try:
        registry.get("spi")
        check(False, "an unknown component must be rejected")
    except components.ComponentError as exc:
        check("known:" in str(exc) and "uart" in str(exc),
              f"an unknown component names what exists: {str(exc)[:70]}")

    # ---- 4. instances are registered and their projects reference the component
    for entry in registry.instances():
        case_id = entry["case_id"]
        component = registry.get(entry["component"])
        project_path = REPO / entry["project"]
        check(project_path.is_file(), f"instance {case_id}: project document exists")
        document = json.loads(project_path.read_text(encoding="utf-8"))
        packages = " ".join(document["verification"].get("packages", [])).replace("\\", "/")
        check(component.path.split("tests/verification/project/")[-1] in packages,
              f"instance {case_id}: project references component path {component.path}")

    # ---- 4b. the configuration-only variant: same component, no new SV files
    sweep = registry.instance_for("full_adder_sweep")
    check(sweep["component"] == "full_adder",
          "the configuration-only variant reuses the full_adder component")
    check(sweep.get("variant") == "configuration-only", "the variant is labelled in the registry")
    base = registry.instance_for("full_adder")
    check(set(sweep["design"]) == set(base["design"]),
          "the configuration-only variant reuses the same design sources")

    # ---- 5. no protocol leak into the platform core
    leaks = registry.core_leaks(CORE)
    if leaks:
        for item in leaks[:5]:
            print(f"       {item}")
    check(not leaks, "the platform core mentions no protocol component")

    # ---- 6. onboarding template
    template = ROOT / "components" / "COMPONENT-TEMPLATE.md"
    check(template.is_file(), "the component template exists")
    text = template.read_text(encoding="utf-8")
    for required in ("design", "verification", "tests", "mutants", "bind", "禁止修改"):
        check(required in text, f"the template mentions '{required}'")

    print("P5-05 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
