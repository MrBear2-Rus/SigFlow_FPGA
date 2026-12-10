import hashlib
import tempfile
import unittest
from pathlib import Path
from check_bundle_freshness import check, DOMAINS

class FreshnessTests(unittest.TestCase):
    def test_changed_missing_and_escape(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); bundle = root/'bundle'; bundle.mkdir()
            source = root/'source.txt'; source.write_bytes(b'one')
            line = hashlib.sha256(b'one').hexdigest()+'  source.txt\n'
            for domain in DOMAINS:
                (bundle/(domain+'-manifest.txt')).write_text(line,encoding='utf-8')
            self.assertEqual(check(bundle,root),[])
            source.write_bytes(b'two')
            self.assertEqual(len(check(bundle,root)),4)
            source.unlink()
            self.assertEqual({x['reason'] for x in check(bundle,root)},{'missing'})
            (bundle/'source-manifest.txt').write_text('0'*64+'  ../outside\n',encoding='utf-8')
            with self.assertRaises(ValueError): check(bundle,root)

if __name__ == '__main__': unittest.main()
