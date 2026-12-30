import json
import importlib.util
from pathlib import Path
import unittest
from jsonschema import Draft7Validator, Draft202012Validator, SchemaError
ROOT = Path(__file__).resolve().parents[3] / 'contracts/pro-agent/v1'
class ContractDraftTest(unittest.TestCase):
    def test_shared_scope_cases(self):
        module_path = ROOT.parents[2] / 'agent/src/sigflow_pro_agent/scope.py'
        spec = importlib.util.spec_from_file_location('pro_scope', module_path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        cases = json.loads((ROOT / 'scope_golden.json').read_text(encoding='utf-8'))
        self.assertGreaterEqual(len(cases), 8)
        for case in cases:
            with self.subTest(case=case['name']):
                self.assertEqual(module.same_pro_scope(case['left'], case['right']), case['matches'])
    def test_shared_subset_edge_cases(self):
        cases = json.loads((ROOT / 'subset_golden.json').read_text(encoding='utf-8'))
        for case in cases:
            with self.subTest(case=case['name']):
                schema = case['schema']
                validator = Draft202012Validator if '2020-12' in schema['$schema'] else Draft7Validator
                if not case['schema_valid']:
                    with self.assertRaises(SchemaError):
                        validator.check_schema(schema)
                    self.assertFalse(case['valid'])
                else:
                    validator.check_schema(schema)
                    self.assertEqual(validator(schema).is_valid(case['document']), case['valid'])
    def test_shared_cases(self):
        cases = json.loads((ROOT / 'golden.json').read_text(encoding='utf-8'))
        self.assertGreaterEqual(len(cases), 45)
        self.assertGreaterEqual(sum(case["valid"] is False for case in cases), 12,
                                "N1-T02 requires at least twelve schema refusal cases")
        for case in cases:
            schema = json.loads((ROOT / (case['schema'] + '.schema.json')).read_text(encoding='utf-8'))
            Draft7Validator.check_schema(schema)
            with self.subTest(case=case['name']):
                self.assertEqual(Draft7Validator(schema).is_valid(case['document']), case['valid'])
if __name__ == '__main__': unittest.main()



