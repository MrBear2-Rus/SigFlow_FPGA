import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).with_name('capture_compiler_deps.py')
class CompilerDependencyTests(unittest.TestCase):
    def test_valid_and_missing_dependency(self):
        with tempfile.TemporaryDirectory(prefix='n1-deps-') as folder:
            root = Path(folder)
            source = root / 'a file.cpp'
            source.write_text('int value;\n', encoding='utf-8')
            dep = root / 'source.obj.d'
            dep.write_text('source.obj: \\\n ' + str(source) + '\n', encoding='utf-8')
            output = root / 'manifest.json'
            cmd = [sys.executable, str(SCRIPT), '--build', str(root), '--output', str(output)]
            good = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
            self.assertEqual(good.returncode, 0, good.stderr)
            doc = json.loads(output.read_text(encoding='utf-8'))
            self.assertEqual(doc['dependency_file_count'], 1)
            self.assertEqual(len(doc['inputs']), 1)
            source.unlink()
            bad = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
            self.assertNotEqual(bad.returncode, 0)

if __name__ == '__main__': unittest.main()
