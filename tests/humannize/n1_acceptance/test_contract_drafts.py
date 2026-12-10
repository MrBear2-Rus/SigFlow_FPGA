import json
from pathlib import Path
import unittest
from jsonschema import Draft7Validator
ROOT = Path(__file__).resolve().parents[3] / 'contracts/pro-agent/v1'
class ContractDraftTest(unittest.TestCase):
    def test_shared_cases(self):
        cases = json.loads((ROOT / 'golden.json').read_text(encoding='utf-8'))
        self.assertGreaterEqual(len(cases), 28)
        for case in cases:
            schema = json.loads((ROOT / (case['schema'] + '.schema.json')).read_text(encoding='utf-8'))
            Draft7Validator.check_schema(schema)
            with self.subTest(case=case['name']):
                self.assertEqual(Draft7Validator(schema).is_valid(case['document']), case['valid'])
if __name__ == '__main__': unittest.main()

