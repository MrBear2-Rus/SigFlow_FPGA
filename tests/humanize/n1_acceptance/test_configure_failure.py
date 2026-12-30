"""N1-T04: a configuration error must stop the graph acceptance runner."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
RUNNER = ROOT / 'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/run-acceptance.ps1'
# Prefer PowerShell 7 (pwsh), but a stock Windows host only ships Windows
# PowerShell 5.1.  The runner is written for both, so pick whichever exists.
POWERSHELL = shutil.which('pwsh') or shutil.which('powershell')

class AcceptanceExitTests(unittest.TestCase):
    def test_invalid_generator_fails_before_build(self):
        if not POWERSHELL:
            self.fail('no PowerShell interpreter (pwsh or powershell) on PATH')
        with tempfile.TemporaryDirectory(prefix='sigflow-n1-t04-') as tmp:
            result = subprocess.run(
                [POWERSHELL, '-NoProfile', '-ExecutionPolicy', 'Bypass',
                 '-File', str(RUNNER), '-BuildDir', tmp,
                 '-Gen', 'SIGFLOW_INVALID_GENERATOR_FOR_NEGATIVE_TEST'],
                cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace',
                timeout=120,
            )
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('SUMMARY acceptance FAILED', result.stdout)
        self.assertNotIn('==== build rtlviewer', result.stdout)
        self.assertNotIn('SUMMARY acceptance passed', result.stdout)

if __name__ == '__main__':
    unittest.main()
