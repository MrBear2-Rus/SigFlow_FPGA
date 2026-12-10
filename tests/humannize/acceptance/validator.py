"""Validate a bounded, local test-evidence bundle. This is not an authorization service.

The checks below are a *local policy gate*: they reject self-approval, expired or
stale approvals, evidence written under an oracle path, path escapes, empty test
sets, skipped cases and non-zero exits.  They do not prove that the source/tool
digests are honest, that the cases cover the requirement, or that the approver is
a real human. Approved bundles require a canonical bundle digest supplied by a
trusted external approval channel; the bundle cannot supply its own trust.
Independent review remains mandatory.
"""
import hashlib
import json
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath

class InvalidBundle(ValueError):
    pass

_HEX = set('0123456789abcdef')

def _require(condition, message):
    if not condition:
        raise InvalidBundle(message)

def _digest(value, name):
    _require(isinstance(value, str) and len(value) == 64 and set(value) <= _HEX,
             'bad digest: ' + name)

def _safe_relative(name, name_of_field):
    """Return a PurePosixPath for a relative POSIX path, or reject it."""
    _require(isinstance(name, str) and name, 'missing ' + name_of_field)
    _require('\\' not in name and ':' not in name, name_of_field + ' must be POSIX/relative')
    parts = PurePosixPath(name)
    _require(not parts.is_absolute() and '..' not in parts.parts, name_of_field + ' escapes root')
    _require(name.strip('/') not in ('', '.'), name_of_field + ' is empty')
    return parts

def _timestamp(value, name):
    _require(isinstance(value, str) and value, 'missing ' + name)
    try:
        parsed = datetime.fromisoformat(value.replace('Z', '+00:00'))
    except ValueError as exc:
        raise InvalidBundle('bad timestamp: ' + name) from exc
    _require(parsed.tzinfo is not None, 'timestamp without timezone: ' + name)
    return parsed

def approval_binding_digest(bundle):
    """Digest bound by a trusted external approval channel, never a bundle field."""
    return hashlib.sha256(json.dumps(bundle, sort_keys=True, separators=(',', ':'),
                                     ensure_ascii=False, allow_nan=False).encode('utf-8')).hexdigest()


def validate(bundle, root, now=None, *, trusted_approval_digest=None, require_approved=False):
    if not isinstance(bundle, dict) or bundle.get('schema_version') != 'sigflow.acceptance.v0':
        raise InvalidBundle('unsupported schema')
    for key in ('task_id', 'source_digest', 'build_digest', 'tool_digest', 'input_digest',
                'contract_digest', 'cwd'):
        _require(isinstance(bundle.get(key), str) and bundle[key], 'missing ' + key)
    for key in ('source_digest', 'build_digest', 'tool_digest', 'input_digest', 'contract_digest'):
        _digest(bundle[key], key)

    # --- approval / authorization policy ---------------------------------
    requested_by = bundle.get('requested_by')
    approved_by = bundle.get('approved_by')
    _require(isinstance(requested_by, str) and requested_by.strip(), 'missing requested_by')
    _require('approved_by' in bundle, 'missing approved_by')

    approval = bundle.get('approval')
    _require(isinstance(approval, dict), 'missing approval')
    status = approval.get('status')
    _require(status in ('candidate', 'approved'), 'bad approval status')
    for key in ('base_source_digest', 'contract_digest', 'oracle_digest'):
        _digest(approval.get(key), 'approval.' + key)
    _require(approval['base_source_digest'] == bundle['source_digest'],
             'stale approval: source digest changed')
    _require(approval['contract_digest'] == bundle['contract_digest'],
             'stale approval: contract/oracle digest changed')

    if status == 'approved':
        _require(isinstance(approved_by, str) and approved_by.strip(), 'missing approved_by')
        _require(approved_by.strip().casefold() != requested_by.strip().casefold(),
                 'self-authorization: normalized identities match')
        approved_at = _timestamp(approval.get('approved_at'), 'approval.approved_at')
        expires_at = _timestamp(approval.get('expires_at'), 'approval.expires_at')
        reference = now if now is not None else datetime.now(timezone.utc)
        if reference.tzinfo is None:
            reference = reference.replace(tzinfo=timezone.utc)
        _require(approved_at <= reference, 'approval is future-dated')
        _require(expires_at > reference, 'expired approval')
        _require(isinstance(trusted_approval_digest, str) and
                 trusted_approval_digest == approval_binding_digest(bundle),
                 'approval is not bound to a trusted external record')
    else:
        # A reviewer role is a requirement, not an approval identity.
        _require(approved_by is None, 'candidate must not name an approver')
        _require(not require_approved, 'candidate is not approved')
        _require(approval.get('approved_at') is None and approval.get('expires_at') is None,
                 'candidate approval must not carry signature timestamps')

    oracle_paths = bundle.get('oracle_paths')
    _require(isinstance(oracle_paths, list) and oracle_paths, 'missing oracle_paths')
    oracle_parts = [_safe_relative(item, 'oracle_paths') for item in oracle_paths]

    argv = bundle.get('argv')
    _require(isinstance(argv, list) and argv and all(isinstance(x, str) and x for x in argv),
             'empty argv')
    cases = bundle.get('cases')
    _require(isinstance(cases, list) and cases, 'zero cases')
    names = set()
    for case in cases:
        _require(isinstance(case, dict) and isinstance(case.get('id'), str) and case['id'],
                 'missing case id')
        _require(case['id'] not in names, 'duplicate case id: ' + case['id'])
        names.add(case['id'])
        _require(case.get('status') == 'passed', 'case not passed: ' + case['id'])
        _require(isinstance(case.get('assertions'), int) and not isinstance(case['assertions'], bool)
                 and case['assertions'] >= 1, 'zero assertions: ' + case['id'])
    _require(type(bundle.get('exit_code')) is int and bundle['exit_code'] == 0,
             'nonzero or missing exit')

    artifacts = bundle.get('artifacts')
    _require(isinstance(artifacts, list) and artifacts, 'missing artifacts')
    root = Path(root).resolve(strict=True)
    for artifact in artifacts:
        _require(isinstance(artifact, dict) and isinstance(artifact.get('path'), str),
                 'bad artifact')
        name = artifact['path']
        parts = _safe_relative(name, 'artifact path')
        # Evidence must not be written on top of the oracle it is supposed to check.
        for oracle in oracle_parts:
            if parts == oracle or oracle in parts.parents:
                raise InvalidBundle('artifact is oracle material: ' + name)
        try:
            path = (root / name).resolve(strict=True)
            path.relative_to(root)
            data = path.read_bytes()
        except (OSError, ValueError) as exc:
            raise InvalidBundle('missing or outside artifact: ' + name) from exc
        _digest(artifact.get('sha256'), 'artifact.sha256')
        if hashlib.sha256(data).hexdigest() != artifact['sha256']:
            raise InvalidBundle('artifact digest mismatch: ' + name)
    return True
