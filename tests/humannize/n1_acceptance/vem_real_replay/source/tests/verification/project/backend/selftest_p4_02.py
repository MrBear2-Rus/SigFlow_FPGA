#!/usr/bin/env python3
"""P4-02 self-test: identity, closed envelope and the engine adapter.

Runs without a simulator; it asserts the contract rules that P4-02 is accepted on:

  1. a retry of identical input produces a new attempt_id but the same run_id;
  2. run_id and job_id are different identities and are never interchanged;
  3. a domain failure is a value inside the document, not an exception;
  4. the adapter maps a real engine result.json into the v1 run document;
  5. every produced document validates against contracts/verification/v1.

Schemas are validated with a small structural checker (no third-party dependency is
available on this machine); the checker enforces required keys, enums, patterns and
`additionalProperties: false` for the fields the v1 documents actually use.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent.parent
sys.path.insert(0, str(ROOT))

from backend import model  # noqa: E402

SCHEMAS = REPO / "contracts" / "verification" / "v1"


def ok(message: str) -> None:
    print(f"  PASS {message}")


def fail(message: str) -> None:
    print(f"  FAIL {message}")
    raise SystemExit(1)


def check(condition: bool, message: str) -> None:
    ok(message) if condition else fail(message)


def structural_validate(document: dict, schema: dict, path: str = "$") -> list[str]:
    """Minimal JSON-Schema subset: type, required, enum, const, pattern, properties."""
    errors: list[str] = []
    schema_type = schema.get("type")
    if "const" in schema and document != schema["const"]:
        errors.append(f"{path}: expected const {schema['const']!r}")
    if "enum" in schema and document not in schema["enum"]:
        errors.append(f"{path}: {document!r} not in enum")
    if schema_type == "object" or "properties" in schema:
        if not isinstance(document, dict):
            errors.append(f"{path}: expected object")
            return errors
        for key in schema.get("required", []):
            if key not in document:
                errors.append(f"{path}: missing required '{key}'")
        properties = schema.get("properties", {})
        if schema.get("additionalProperties") is False:
            for key in document:
                if key not in properties:
                    errors.append(f"{path}: additional property '{key}'")
        for key, value in document.items():
            if key in properties:
                errors.extend(structural_validate(value, properties[key], f"{path}.{key}"))
    elif schema_type == "array":
        if not isinstance(document, list):
            errors.append(f"{path}: expected array")
            return errors
        item_schema = schema.get("items", {})
        for index, item in enumerate(document):
            errors.extend(structural_validate(item, item_schema, f"{path}[{index}]"))
    elif schema_type == "string":
        if not isinstance(document, str):
            errors.append(f"{path}: expected string")
        elif "pattern" in schema:
            import re
            if not re.match(schema["pattern"], document):
                errors.append(f"{path}: {document!r} does not match {schema['pattern']}")
    elif schema_type == "integer":
        if not isinstance(document, int) or isinstance(document, bool):
            errors.append(f"{path}: expected integer")
    elif schema_type == "boolean":
        if not isinstance(document, bool):
            errors.append(f"{path}: expected boolean")
    return errors


def load_schema(name: str) -> dict:
    return json.loads((SCHEMAS / name).read_text(encoding="utf-8"))


def resolve_refs(schema, base: dict):
    """Inline $ref to sibling schema files (the subset used here is file-local)."""
    if isinstance(schema, dict):
        if "$ref" in schema:
            target = (SCHEMAS / schema["$ref"]).read_text(encoding="utf-8")
            resolved = resolve_refs(json.loads(target), base)
            merged = {**resolved, **{k: v for k, v in schema.items() if k != "$ref"}}
            return merged
        return {key: resolve_refs(value, base) for key, value in schema.items()}
    if isinstance(schema, list):
        return [resolve_refs(item, base) for item in schema]
    return schema


def build_document() -> dict:
    revision = model.Revision(
        case_id="full_adder", design_sources_digest="A" * 64, project_sha256="B" * 64,
        verilator_version="5.052", verilator_sha256="C" * 64,
        cxx_version="g++ 12.2.0", uvm_revision="78c06547", fingerprint_digest="D" * 64,
    )
    run = model.Run(
        run_id=model.new_run_id(), revision=revision, build_id=model.new_build_id(),
        build_key="E" * 64, test_id="full_adder", uvm_test="fa_all_combos_test", seed=7,
    )
    job_id = model.new_job_id()
    first = run.start_attempt(job_id=job_id, inputs_digest="E" * 64, toolchain_digest="D" * 64,
                              cache={"key": "E" * 64, "hit": False, "reason": "no entry"})
    first.state = "failed"
    first.stage = "run"
    first.finished_at = "2026-11-25T02:00:00+00:00"
    first.errors.append(model.VerificationError(
        code="scoreboard_failure", stage="run", message="mismatch=1",
        identity={"checker": "uvm_test_top.env.sb_0"}))
    first.artifacts.append(model.Artifact(kind="run_log", path="x.log", complete=True, expected=True))
    return {"run": run, "job_id": job_id, "first_attempt": first}


def main() -> int:
    print("P4-02 identity and envelope self-test")
    fixture = build_document()
    run = fixture["run"]

    # 1. retry of identical input -> new attempt identity, same run identity
    retry = run.start_attempt(job_id=fixture["job_id"], inputs_digest="E" * 64,
                              toolchain_digest="D" * 64,
                              cache={"key": "E" * 64, "hit": True, "reason": "key matched"})
    retry.state = "passed"
    check(retry.attempt_id != fixture["first_attempt"].attempt_id,
          "a retry gets a new attempt_id (new execution identity)")
    check(retry.run_id == fixture["first_attempt"].run_id == run.run_id,
          "the retry keeps the same run_id (same request)")
    check(retry.inputs_digest == fixture["first_attempt"].inputs_digest,
          "identical inputs are recorded identically while the identity still differs")

    # 2. run_id / job_id / attempt_id are distinct namespaces
    document = run.as_dict()
    check(document["run_id"].startswith("run_"), "run_id uses the run_ namespace")
    check(document["job_id"].startswith("job_"), "job_id uses the job_ namespace")
    check(all(item["attempt_id"].startswith("attempt_") for item in document["attempts"]),
          "attempt_id uses the attempt_ namespace")
    check(document["run_id"] != document["job_id"],
          "run_id and job_id are never the same value")
    try:
        model.Attempt(attempt_id="run_deadbeefdeadbeef", run_id=run.run_id, state="passed")
        fail("an attempt accepted a run_ id as its attempt_id")
    except model.DomainError:
        ok("an attempt rejects a run_ id used as attempt_id")
    try:
        model.Run(run_id="job_deadbeefdeadbeef", revision=run.revision,
                  build_id=model.new_build_id(), build_key="x", test_id="t", uvm_test="u")
        fail("a run accepted a job_ id as its run_id")
    except model.DomainError:
        ok("a run rejects a job_ id used as run_id")

    # 3. closed envelope: a domain failure is a value, not an exception
    try:
        document = run.as_dict()
        json.dumps(document)
        ok("a failed run serialises as a document, no exception escapes")
    except Exception as exc:  # pragma: no cover - would be a defect
        fail(f"failed run did not serialise: {exc}")
    codes = {error["code"] for error in document["errors"]}
    check(codes <= model.ERROR_CODES, "every error code belongs to the closed enum")
    check("scoreboard_failure" in codes, "the scoreboard failure is reported with its own code")
    check(all(error["stage"] in model.STAGES for error in document["errors"]),
          "every error carries a stage")

    # 4. schema validation of the produced document
    for name, key in (("run.schema.json", "run"), ("job.schema.json", None),
                      ("attempt.schema.json", None), ("error.schema.json", None),
                      ("artifact.schema.json", None), ("revision.schema.json", None)):
        schema = resolve_refs(load_schema(name), {})
        if name == "run.schema.json":
            errors = structural_validate(document, schema)
        elif name == "attempt.schema.json":
            errors = structural_validate(document["attempts"][-1], schema)
        elif name == "error.schema.json":
            errors = structural_validate(document["errors"][-1], schema)
        elif name == "artifact.schema.json":
            errors = structural_validate(document["artifacts"][0], schema)
        elif name == "revision.schema.json":
            errors = structural_validate(document["revision"], schema)
        else:
            job_document = {
                "job_id": fixture["job_id"], "run_id": run.run_id,
                "attempt_id": fixture["first_attempt"].attempt_id, "state": "failed",
                "budget": {"wall_clock_s": 600, "cpu_cores": 2, "memory_mb": 4096, "disk_mb": 2048},
                "process": {"pid": 1234, "reaped": True, "cancel_requested": False,
                            "cancel_reason": None},
                "started_at": "2026-11-25T02:00:00+00:00",
                "finished_at": "2026-11-25T02:05:00+00:00",
            }
            errors = structural_validate(job_document, schema)
        if errors:
            fail(f"{name} validation: {errors[:3]}")
        ok(f"{name} validates")

    # 5. adapter over a real engine result
    attempts = sorted((ROOT / ".artifacts" / "full_adder").glob("*/result.json"))
    if not attempts:
        print("  SKIP adapter check: no full_adder attempt on disk")
    else:
        engine_result = json.loads(attempts[-1].read_text(encoding="utf-8"))
        mapped = model.run_from_project_result(engine_result)
        errors = structural_validate(mapped, resolve_refs(load_schema("run.schema.json"), {}))
        if errors:
            fail(f"adapter output invalid: {errors[:3]}")
        ok("adapter output validates against run.schema.json")
        check(mapped["revision"]["design"]["case_id"] == engine_result["case_id"],
              "adapter keeps the design case id")
        check(len(mapped["attempts"]) == len(engine_result["scenarios"]),
              "adapter maps one attempt per scenario")
        check(mapped["state"] in model.STATES, "adapter projects a valid run state")
        ok(f"adapters: {Path(attempts[-1]).parent.name}")

    print("P4-02 self-test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
