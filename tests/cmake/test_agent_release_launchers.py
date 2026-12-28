import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
import unittest
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('package_agent',ROOT/'tools/package_agent_release.py')
packager=importlib.util.module_from_spec(spec);spec.loader.exec_module(packager)

@unittest.skipUnless(os.name=='nt','Windows release launchers')
class ReleaseLaunchersTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.repo=self.root/'repo';self.output=self.root/'release'
        for directory,package in [('agent','src'),('sigflowAgent','sigflow_teaching_core')]:
            (self.repo/directory/package).mkdir(parents=True)
        (self.repo/'contracts/edu-agent/v1').mkdir(parents=True)
        with patch.object(packager,'ROOT',self.repo),patch.object(packager.subprocess,'run'),patch.object(sys,'argv',['package_agent_release.py','--output',str(self.output)]):
            self.assertEqual(packager.main(),0)

    def test_missing_runtime_does_not_search_ambient_python(self):
        env=os.environ.copy();env.pop('SIGFLOW_EDU_AGENT_PYTHON',None)
        env['PATH']=os.environ['SystemRoot']+';'+os.environ['SystemRoot']+'/System32'
        for name in ['run-agent.cmd','install-agent.cmd']:
            result=subprocess.run('call "'+str(self.output/name)+'"',shell=True,env=env,capture_output=True,text=True,errors='replace')
            self.assertEqual(result.returncode,2,result.stderr)
            self.assertIn('standalone Python',result.stderr)

    def test_installed_agent_wheel_includes_selector(self):
        metadata=tomllib.loads((ROOT/'agent/pyproject.toml').read_text(encoding='utf-8'))
        self.assertIn('bin/select-python.cmd',metadata['tool']['setuptools']['script-files'])

if __name__=='__main__':unittest.main()
