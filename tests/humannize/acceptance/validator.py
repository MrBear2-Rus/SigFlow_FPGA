"""Validate a bounded, local test-evidence bundle. This is not an authorization service."""
import hashlib
import json
from pathlib import Path, PurePosixPath

class InvalidBundle(ValueError):
    pass

def validate(bundle, root):
    if not isinstance(bundle, dict) or bundle.get('schema_version') != 'sigflow.acceptance.v0':
        raise InvalidBundle('unsupported schema')
    for key in ('task_id', 'source_digest', 'build_digest', 'tool_digest', 'input_digest', 'contract_digest', 'cwd'):
        if not isinstance(bundle.get(key), str) or not bundle[key]:
            raise InvalidBundle('missing ' + key)
    for key in ('source_digest', 'build_digest', 'tool_digest', 'input_digest', 'contract_digest'):
        if len(bundle[key]) != 64 or any(c not in '0123456789abcdef' for c in bundle[key]):
            raise InvalidBundle('bad digest: ' + key)
    argv = bundle.get('argv')
    if not isinstance(argv, list) or not argv or not all(isinstance(x, str) and x for x in argv):
        raise InvalidBundle('empty argv')
    cases = bundle.get('cases')
    if not isinstance(cases, list) or not cases:
        raise InvalidBundle('zero cases')
    names = set()
    for case in cases:
        if not isinstance(case, dict) or not isinstance(case.get('id'), str) or not case['id'] or case['id'] in names:
            raise InvalidBundle('missing or duplicate case id')
        names.add(case['id'])
        if case.get('status') != 'passed':
            raise InvalidBundle('case not passed')
        if not isinstance(case.get('assertions'), int) or isinstance(case['assertions'], bool) or case['assertions'] < 1:
            raise InvalidBundle('zero assertions')
    if type(bundle.get('exit_code')) is not int or bundle['exit_code'] != 0:
        raise InvalidBundle('nonzero or missing exit')
    artifacts = bundle.get('artifacts')
    if not isinstance(artifacts, list) or not artifacts:
        raise InvalidBundle('missing artifacts')
    root = Path(root).resolve(strict=True)
    for artifact in artifacts:
        if not isinstance(artifact, dict) or not isinstance(artifact.get('path'), str):
            raise InvalidBundle('bad artifact')
        name = artifact['path']
        parts = PurePosixPath(name)
        if not name or '\\' in name or ':' in name or parts.is_absolute() or '..' in parts.parts:
            raise InvalidBundle('artifact path outside root')
        try:
            path = (root / name).resolve(strict=True)
            path.relative_to(root)
            data = path.read_bytes()
        except (OSError, ValueError) as exc:
            raise InvalidBundle('missing or outside artifact') from exc
        if hashlib.sha256(data).hexdigest() != artifact.get('sha256'):
            raise InvalidBundle('artifact digest mismatch')
    return True
