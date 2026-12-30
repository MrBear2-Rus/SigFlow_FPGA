"""Prove launcher and DLL checks do not fall back to ambient Conda/PATH."""
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PYTHON = ROOT / 'agent/.venv/Scripts/python.exe'
GCC = Path(os.environ.get("SIGFLOW_TEST_MINGW_ROOT", ROOT / "3rd/mingw-msvcrt/mingw64")) / "bin/gcc.exe"

@unittest.skipUnless(os.name == 'nt' and PYTHON.exists(), 'requires project standalone venv')
class LauncherTests(unittest.TestCase):
    def test_launchers_work_without_python_on_path_and_ignore_pythonpath(self):
        env = os.environ.copy()
        env['PATH'] = os.environ['SystemRoot'] + ';' + os.environ['SystemRoot'] + '/System32'
        env.pop('SIGFLOW_EDU_AGENT_PYTHON', None)
        env['PYTHONPATH'] = 'C:/nonexistent/injected-pythonpath'
        for relative in ('agent/bin/sigflow-edu-agent.cmd', 'sigflowAgent/bin/sigflow-shared-u2.cmd',
                         'sigflowAgent/bin/sigflow-deepseek.cmd', 'sigflowAgent/bin/sigflow-u2-host.cmd'):
            with self.subTest(launcher=relative):
                result = subprocess.run('call "' + str(ROOT / relative) + '" --help',
                    shell=True, env=env, capture_output=True, text=True, errors='replace', timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('usage:', result.stdout)

    def test_version_probe_does_not_execute_ambient_sitecustomize(self):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder)/'sitecustomize.py').write_text('print("AMBIENT_SITE_CUSTOMIZE")')
            env=os.environ.copy();env.pop('SIGFLOW_EDU_AGENT_PYTHON',None)
            env['PYTHONPATH']=folder
            result=subprocess.run('call "'+str(ROOT/'agent/bin/sigflow-edu-agent.cmd')+'" --help',
                shell=True,env=env,capture_output=True,text=True,errors='replace',timeout=30)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertNotIn('AMBIENT_SITE_CUSTOMIZE',result.stdout+result.stderr)

    def test_selector_does_not_fall_back_to_ambient_python(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / 'select-python.cmd'
            target.write_bytes((ROOT / 'agent/bin/select-python.cmd').read_bytes())
            env = os.environ.copy(); env.pop('SIGFLOW_EDU_AGENT_PYTHON', None)
            result = subprocess.run('call "' + str(target) + '"', shell=True, env=env,
                capture_output=True, text=True, errors='replace', timeout=30)
            self.assertEqual(result.returncode, 2)
            self.assertIn('not configured', result.stderr)

@unittest.skipUnless(os.name == 'nt' and GCC.exists(), 'requires project GCC')
class DependencyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='sigflow-dll-isolation-')
        cls.folder = Path(cls.temp.name)
        cls.deps = cls.folder / 'ambient'; cls.deps.mkdir()
        (cls.folder / 'dep.c').write_text('__declspec(dllexport) int answer(void) { return 7; }')
        (cls.folder / 'main.c').write_text('__declspec(dllimport) int answer(void); __declspec(dllexport) int use(void) { return answer(); }')
        for args in ([str(GCC), '-shared', str(cls.folder/'dep.c'), '-o', str(cls.deps/'hidden_dep.dll'),
                       '-Wl,--out-implib,' + str(cls.deps/'libhidden_dep.a')],
                     [str(GCC), '-shared', str(cls.folder/'main.c'), '-L'+str(cls.deps), '-lhidden_dep', '-o', str(cls.folder/'consumer.dll')]):
            result = subprocess.run(args, capture_output=True, text=True, errors='replace', timeout=60)
            if result.returncode: raise RuntimeError(result.stderr)
        spec = importlib.util.spec_from_file_location('pecheck', ROOT/'tools/check_pe_import_names.py')
        cls.check = importlib.util.module_from_spec(spec); spec.loader.exec_module(cls.check)

    @classmethod
    def tearDownClass(cls): cls.temp.cleanup()

    def audit(self, directories):
        return self.check.audit_binary(self.folder/'consumer.dll', directories + [GCC.parent], [],
            self.check.WIN_SYSTEM32, {}, {})

    def test_ambient_path_cannot_satisfy_missing_transitive_dll(self):
        previous = os.environ.get('PATH', '')
        try:
            os.environ['PATH'] = str(self.deps) + ';' + previous
            report = self.audit([])
        finally: os.environ['PATH'] = previous
        self.assertIn('hidden_dep.dll', [item['dll'] for item in report['unresolved_normal']])

    def test_explicit_runtime_directory_satisfies_imports_and_symbols(self):
        report = self.audit([self.deps])
        self.assertEqual(report['unresolved_normal'], [])
        self.assertEqual(report['symbol_coverage']['missing_normal_symbols'], [])
        self.assertEqual(report['normal_arch_mismatch_count'], 0)

if __name__ == '__main__': unittest.main()
