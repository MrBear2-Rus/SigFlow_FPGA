import copy
import hashlib
import tempfile
from pathlib import Path
import unittest
import json
from jsonschema import Draft7Validator
from validator import InvalidBundle, validate

class BundleTests(unittest.TestCase):
    def test_valid_and_refusals(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'report.txt').write_bytes(b'result')
            bundle = {'schema_version':'sigflow.acceptance.v0','task_id':'N1-T05',
                **{key:'a'*64 for key in ('source_digest','build_digest','tool_digest','input_digest','contract_digest')},
                'cwd':'workspace','argv':['ctest'],'exit_code':0,
                'cases':[{'id':'case-1','status':'passed','assertions':1}],
                'artifacts':[{'path':'report.txt','sha256':hashlib.sha256(b'result').hexdigest()}]}
            self.assertTrue(validate(bundle, root))
            schema = json.loads((Path(__file__).parent / 'manifest.schema.json').read_text(encoding='utf-8'))
            Draft7Validator.check_schema(schema)
            self.assertTrue(Draft7Validator(schema).is_valid(bundle))
            for key in ('source_digest','build_digest','tool_digest','input_digest','contract_digest'):
                malformed = copy.deepcopy(bundle)
                malformed[key] += '\n'
                with self.subTest(digest=key):
                    self.assertFalse(Draft7Validator(schema).is_valid(malformed))
                    with self.assertRaises(InvalidBundle): validate(malformed, root)
            malformed = copy.deepcopy(bundle)
            malformed['artifacts'][0]['sha256'] += '\n'
            self.assertFalse(Draft7Validator(schema).is_valid(malformed))
            with self.assertRaises(InvalidBundle): validate(malformed, root)
            variants=[]
            for key, value in [('schema_version','unknown'),('task_id',''),('source_digest','x'),('argv',[]),('exit_code',1),('cases',[]),('artifacts',[])]:
                bad=copy.deepcopy(bundle); bad[key]=value; variants.append(bad)
            for value in ('skipped','not_run','failed'):
                bad=copy.deepcopy(bundle); bad['cases'][0]['status']=value; variants.append(bad)
            for value in (0, True):
                bad=copy.deepcopy(bundle); bad['cases'][0]['assertions']=value; variants.append(bad)
            for path in ('../report.txt','C:/outside','missing.txt'):
                bad=copy.deepcopy(bundle); bad['artifacts'][0]['path']=path; variants.append(bad)
            bad=copy.deepcopy(bundle); bad['artifacts'][0]['sha256']='0'*64; variants.append(bad)
            bad=copy.deepcopy(bundle); bad['cases'].append(copy.deepcopy(bad['cases'][0])); variants.append(bad)
            for index, bad in enumerate(variants):
                with self.subTest(index=index), self.assertRaises(InvalidBundle): validate(bad, root)
if __name__ == '__main__': unittest.main()
