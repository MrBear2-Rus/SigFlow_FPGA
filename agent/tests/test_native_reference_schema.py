"""Shape and data-isolation checks for the optional native reference channel."""

from pathlib import Path
import unittest

from sigflow_edu_agent.contract_schema import ContractSchemaValidator, SchemaValidationError


SCHEMA = "u2-native-reference.schema.json"
SCHEMA_DIR = Path(__file__).resolve().parents[2] / "contracts" / "edu-agent" / "v1" / "schemas"
VERSION = "u2.native-reference.v1"
REVIEW_POLICY = "u2-reviewed-reference.v1"
IDENTITY = {"schema_version": VERSION, "session_id": "sess-1", "run_id": "run-1"}
ACTION_ID = "reference-" + "c" * 32
CONFIRM = {
    "action_id": ACTION_ID,
    "expected_version": "8",
    "challenge_id": "a" * 32,
    "receipt_id": "ui-receipt-7",
}
STATE = {
    **IDENTITY,
    "state_version": "8",
    "status": "awaiting_confirmation",
    "challenge": {
        "challenge_id": CONFIRM["challenge_id"],
        "action_id": ACTION_ID,
        "state_version": "8",
        "expires_at_epoch": "1800000000",
        "receipt_scope": {
            "session_id": "u2-internal-session",
            "project_id": "project",
            "revision": "rev-3",
            "issue": "full-adder-carry-cin",
            "policy": REVIEW_POLICY,
            "level": "l4",
        },
    },
}
BODY = {
    **IDENTITY,
    "state_version": "9",
    "reference_id": "synthetic-reference",
    "sha256": "b" * 64,
    "policy": REVIEW_POLICY,
    "revision": "rev-3",
    "content": "合成测试材料",
}


class NativeReferenceSchemaTests(unittest.TestCase):
    def setUp(self):
        self.validator = ContractSchemaValidator(SCHEMA_DIR)

    def validate(self, value, shape):
        self.validator.validate(value, SCHEMA, "#/$defs/" + shape)

    def test_only_opt_in_capability_has_the_extension_version(self):
        capability = {"schema_version": VERSION, "available": True}
        self.validate(capability, "capability")
        for value in (False, 1, "true"):
            with self.subTest(value=value), self.assertRaises(SchemaValidationError):
                self.validate(dict(capability, available=value), "capability")
        with self.assertRaises(SchemaValidationError):
            self.validate(dict(capability, ui_token="secret"), "capability")

    def test_requests_have_distinct_closed_shapes(self):
        request = {"action_id": "request-1", "expected_version": "0"}
        self.validate(request, "request")
        self.validate(CONFIRM, "confirm")
        self.validate({"expected_version": "9"}, "bodyRequest")
        for version in (0, "-1", "01", "1\n", "1e2", "9" * 20):
            with self.subTest(version=version), self.assertRaises(SchemaValidationError):
                self.validate(dict(request, expected_version=version), "request")
        for payload, shape in (
            (dict(request, revision="rev-3"), "request"),
            (dict(request, action_id="request-1\n"), "request"),
            (CONFIRM, "request"),
            ({k: v for k, v in CONFIRM.items() if k != "receipt_id"}, "confirm"),
            (dict(CONFIRM, receipt_id="ui-receipt-0"), "confirm"),
            (dict(CONFIRM, challenge_id="a" * 31), "confirm"),
            (request, "bodyRequest"),
        ):
            with self.subTest(shape=shape, payload=payload), self.assertRaises(SchemaValidationError):
                self.validate(payload, shape)

    def test_only_waiting_state_accepts_a_challenge(self):
        self.validate(STATE, "state")
        self.validator.validate(STATE, SCHEMA)
        for status in ("unavailable", "eligible", "pending", "confirmed", "reconciliation_required"):
            value = dict(IDENTITY, state_version="9", status=status)
            with self.subTest(status=status):
                self.validate(value, "state")
                with self.assertRaises(SchemaValidationError):
                    self.validate(dict(value, challenge=STATE["challenge"]), "state")
        with self.assertRaises(SchemaValidationError):
            self.validate({k: v for k, v in STATE.items() if k != "challenge"}, "state")
        with self.assertRaises(SchemaValidationError):
            self.validate(dict(STATE, reason="an unredacted error string"), "state")
        with self.assertRaises(SchemaValidationError):
            self.validate(dict(STATE, challenge=dict(STATE["challenge"], receipt_id="ui-receipt-7")), "state")

    def test_body_and_action_receipt_omit_private_fields(self):
        receipt = dict(IDENTITY, accepted=True, pending=True, replay=False)
        self.validate(receipt, "actionResult")
        self.validate(BODY, "body")
        for name in ("content", "receipt_id", "reviewers", "native_reference_token"):
            with self.subTest(name=name), self.assertRaises(SchemaValidationError):
                self.validate(dict(receipt) | {name: "private"}, "actionResult")
        for name in ("receipt_id", "reviewers", "native_reference_token", "challenge"):
            with self.subTest(name=name), self.assertRaises(SchemaValidationError):
                self.validate(dict(BODY) | {name: "private"}, "body")
        with self.assertRaises(SchemaValidationError):
            self.validate(dict(BODY, sha256="B" * 64), "body")
        with self.assertRaises(SchemaValidationError):
            self.validate(dict(BODY, content="a" * 32769), "body")
