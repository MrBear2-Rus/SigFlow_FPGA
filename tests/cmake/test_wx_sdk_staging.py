import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('stage_wx_sdk', ROOT/'tools/stage_wx_sdk.py')
stager = importlib.util.module_from_spec(spec); spec.loader.exec_module(stager)

class SDKStagingTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name); self.source = self.root/'source'; self.build=self.root/'build'
        (self.source/'include/wx').mkdir(parents=True)
        (self.source/'include/wx/version.h').write_text('fixture')
        (self.source/'docs').mkdir(); (self.source/'docs/licence.txt').write_text('fixture notice')
        self.libs = self.build/'lib/gcc_x64_dll'
        (self.libs/'mswud/wx').mkdir(parents=True)
        (self.libs/'mswud/wx/setup.h').write_text('fixture config')
        self.destination = self.root/'sdk'

    def test_incomplete_sdk_fails_before_creating_destination(self):
        with self.assertRaises(ValueError): stager.stage(self.source,self.build,self.destination)
        self.assertFalse(self.destination.exists())

    def test_existing_destination_is_not_overwritten(self):
        self.destination.mkdir(); sentinel=self.destination/'keep'; sentinel.write_text('user data')
        with self.assertRaises(ValueError): stager.stage(self.source,self.build,self.destination)
        self.assertEqual(sentinel.read_text(),'user data')

    def test_manifest_is_valid_json_and_licenses_are_included(self):
        for index in range(14): (self.libs/f'fixture{index}.dll').write_bytes(b'fixture')
        stager.stage(self.source,self.build,self.destination)
        manifest=json.loads((self.destination/'manifest.json').read_text())
        self.assertEqual(len(manifest['files']),14)
        self.assertEqual((self.destination/'debug/lib/mswud/wx/setup.h').read_text(),'fixture config')
        self.assertTrue((self.destination/'licenses/licence.txt').exists())

if __name__ == '__main__': unittest.main()
