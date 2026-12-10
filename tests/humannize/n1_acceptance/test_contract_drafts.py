"""Exploratory v0 schema checks; production cross-language parity is pending."""
import copy
import json
from pathlib import Path
import unittest
from jsonschema import Draft7Validator

ROOT = Path(__file__).resolve().parents[3] / 'contracts/pro-agent/v1'
SCOPE = {'snapshot_id': 'snapshot-1', 'target_id': 'uart-1'}
SAMPLES = {
    'context': {'schema_version': 'sigflow.pro.context.v0', 'context_id': 'ctx-1', 'scope': SCOPE, 'completeness': 'unknown'},
    'problem': {'schema_version': 'sigflow.pro.problem.v0', 'problem_id': 'prob-1', 'scope': SCOPE, 'status': 'open', 'summary': 'investigate'},
    'evidence': {'schema_version': 'sigflow.pro.evidence.v0', 'evidence_id': 'ev-1', 'scope': SCOPE, 'kind': 'report', 'locator': {'line': 1}, 'completeness': 'incomplete'},
}

class ContractDraftTest(unittest.TestCase):
    def test_schema_and_rejections(self):
        for name, sample in SAMPLES.items():
            schema = json.loads((ROOT / (name + '.schema.json')).read_text(encoding='utf-8'))
            Draft7Validator.check_schema(schema)
            validator = Draft7Validator(schema)
            self.assertTrue(validator.is_valid(sample), name)
            for mutator in ('missing_id', 'missing_target', 'wrong_version', 'empty_snapshot'):
                bad = copy.deepcopy(sample)
                if mutator == 'missing_id': del bad[name + '_id']
                elif mutator == 'missing_target': del bad['scope']['target_id']
                elif mutator == 'wrong_version': bad['schema_version'] = 'future'
                else: bad['scope']['snapshot_id'] = ''
                self.assertFalse(validator.is_valid(bad), (name, mutator))

if __name__ == '__main__': unittest.main()
