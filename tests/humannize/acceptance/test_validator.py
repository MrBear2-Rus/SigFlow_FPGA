import copy
import hashlib
import json
import tempfile
import unittest
from datetime import datetime, timezone
from pathlib import Path

from jsonschema import Draft7Validator
from validator import InvalidBundle, validate, approval_binding_digest

NOW = datetime(2026, 12, 11, 12, 0, 0, tzinfo=timezone.utc)
H = lambda text: hashlib.sha256(text).hexdigest()


def base_bundle(report_sha, source, contract, oracle):
    return {
        'schema_version': 'sigflow.acceptance.v0',
        'task_id': 'N1-T05',
        'requested_by': 'implementer-role',
        'approved_by': 'independent-reviewer-role',
        'approval': {
            'status': 'approved',
            'base_source_digest': source,
            'contract_digest': contract,
            'oracle_digest': oracle,
            'approved_at': '2026-12-10T00:00:00Z',
            'expires_at': '2027-12-31T00:00:00Z',
        },
        'oracle_paths': ['oracles'],
        'source_digest': source,
        'build_digest': H(b'build'),
        'tool_digest': H(b'tool'),
        'input_digest': H(b'input'),
        'contract_digest': contract,
        'cwd': 'workspace',
        'argv': ['ctest', '--output-on-failure'],
        'exit_code': 0,
        'cases': [{'id': 'case-1', 'status': 'passed', 'assertions': 1}],
        'artifacts': [{'path': 'report.txt', 'sha256': report_sha}],
    }


class BundleTests(unittest.TestCase):
    def test_valid_and_refusals(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'report.txt').write_bytes(b'result')
            (root / 'oracles').mkdir()
            (root / 'oracles' / 'golden.txt').write_bytes(b'oracle')
            source = H(b'source')
            contract = H(b'contract')
            oracle = H(b'oracle')
            bundle = base_bundle(H(b'result'), source, contract, oracle)
            self.assertTrue(validate(bundle, root, now=NOW,
                                     trusted_approval_digest=approval_binding_digest(bundle)))
            with self.assertRaises(InvalidBundle):
                validate(bundle, root, now=NOW)
            schema = json.loads((Path(__file__).parent / 'manifest.schema.json').read_text(encoding='utf-8'))
            Draft7Validator.check_schema(schema)
            self.assertTrue(Draft7Validator(schema).is_valid(bundle))
            # A candidate bundle is valid without pretending to be signed.
            candidate = copy.deepcopy(bundle)
            candidate['approval'].update(status='candidate', approved_at=None, expires_at=None)
            candidate['approved_by'] = None
            self.assertTrue(validate(candidate, root, now=NOW))
            self.assertTrue(Draft7Validator(schema).is_valid(candidate))
            with self.assertRaises(InvalidBundle):
                validate(candidate, root, now=NOW, require_approved=True)
            fake_candidate = copy.deepcopy(candidate)
            fake_candidate['approved_by'] = 'reviewer-role (not signed)'
            with self.assertRaises(InvalidBundle):
                validate(fake_candidate, root, now=NOW)
            # Even a newly trusted record cannot authorize the same normalized identity.
            self_approved = copy.deepcopy(bundle)
            self_approved['approved_by'] = ' IMPLEMENTER-ROLE '
            with self.assertRaises(InvalidBundle):
                validate(self_approved, root, now=NOW,
                         trusted_approval_digest=approval_binding_digest(self_approved))
            changed = copy.deepcopy(bundle)
            changed['tool_digest'] = H(b'other-tool')
            with self.assertRaises(InvalidBundle):
                validate(changed, root, now=NOW,
                         trusted_approval_digest=approval_binding_digest(bundle))

            variants = {}

            def add(name, mutate, schema_valid):
                bad = copy.deepcopy(bundle)
                mutate(bad)
                variants[name] = (bad, schema_valid)

            add('unsupported-schema', lambda b: b.update(schema_version='unknown'), False)
            add('missing-task', lambda b: b.update(task_id=''), False)
            add('missing-requester', lambda b: b.update(requested_by=''), False)
            add('missing-approver', lambda b: b.update(approved_by=''), False)
            add('self-authorization', lambda b: b.update(approved_by=b['requested_by']), True)
            add('missing-approval', lambda b: b.pop('approval'), False)
            add('bad-approval-status',
                lambda b: b['approval'].update(status='signed'), False)
            add('candidate-with-signature',
                lambda b: b['approval'].update(status='candidate'), False)
            add('expired-approval',
                lambda b: b['approval'].update(expires_at='2020-01-01T00:00:00Z'), True)
            add('future-approval',
                lambda b: b['approval'].update(approved_at='2030-01-01T00:00:00Z'), True)
            add('stale-source',
                lambda b: b['approval'].update(base_source_digest='a' * 64), True)
            add('changed-oracle-contract',
                lambda b: b['approval'].update(contract_digest='b' * 64), True)
            add('missing-oracle-paths', lambda b: b.update(oracle_paths=[]), False)
            add('oracle-path-escape', lambda b: b.update(oracle_paths=['../oracle']), True)
            add('artifact-under-oracle',
                lambda b: b['artifacts'][0].update(path='oracles/golden.txt'), True)
            add('path-escape', lambda b: b['artifacts'][0].update(path='../report.txt'), True)
            add('absolute-path', lambda b: b['artifacts'][0].update(path='C:/outside'), True)
            add('missing-artifact', lambda b: b['artifacts'][0].update(path='missing.txt'), True)
            add('bad-artifact-digest',
                lambda b: b['artifacts'][0].update(sha256='0' * 64), True)
            add('empty-argv', lambda b: b.update(argv=[]), False)
            add('zero-cases', lambda b: b.update(cases=[]), False)
            add('zero-assertions',
                lambda b: b['cases'][0].update(assertions=0), False)
            add('bool-assertions',
                lambda b: b['cases'][0].update(assertions=True), False)
            add('duplicate-case',
                lambda b: b['cases'].append(copy.deepcopy(b['cases'][0])), True)
            add('nonzero-exit', lambda b: b.update(exit_code=1), False)
            add('empty-artifacts', lambda b: b.update(artifacts=[]), False)
            for status in ('skipped', 'not_run', 'failed'):
                add('status-' + status,
                    lambda b, s=status: b['cases'][0].update(status=s), False)
            for key in ('source_digest', 'build_digest', 'tool_digest',
                        'input_digest', 'contract_digest'):
                add('bad-digest-' + key,
                    lambda b, k=key: b.update({k: b[k] + '\n'}), False)
            add('bad-artifact-sha-newline',
                lambda b: b['artifacts'][0].update(sha256=b['artifacts'][0]['sha256'] + '\n'),
                False)

            for name, (bad, schema_valid) in variants.items():
                with self.subTest(name=name):
                    self.assertEqual(Draft7Validator(schema).is_valid(bad), schema_valid)
                    with self.assertRaises(InvalidBundle):
                        validate(bad, root, now=NOW,
                                 trusted_approval_digest=approval_binding_digest(bad))


if __name__ == '__main__':
    unittest.main()
