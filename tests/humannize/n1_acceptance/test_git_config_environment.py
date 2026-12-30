"""Prove that empty values, quoting and existing overrides survive transport."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from git_config_environment import preserve_git_config


class GitEnvironmentTests(unittest.TestCase):
    def test_empty_and_quoted_values_survive_a_ctest_like_environment(self):
        with tempfile.TemporaryDirectory() as directory:
            repo=Path(directory)
            subprocess.run(['git','init','-q',str(repo)],check=True,capture_output=True)
            env=os.environ.copy()
            env.update(GIT_CONFIG_COUNT='2',GIT_CONFIG_KEY_0='n1.empty',GIT_CONFIG_VALUE_0='',
                       GIT_CONFIG_KEY_1='n1.quoted',GIT_CONFIG_VALUE_1="space 'quote; $ and ` are data")
            def config(candidate):
                return subprocess.run(['git','-C',str(repo),'config','--null','--list'],
                                      env=candidate,capture_output=True,check=True).stdout
            before=config(env)
            transported=preserve_git_config(repo,env)
            # CTest removes environment entries whose values are empty.
            transported={k:v for k,v in transported.items() if v!=''}
            self.assertTrue(config(transported)==before, 'transport altered Git configuration')
            self.assertEqual(env['GIT_CONFIG_COUNT'],'2')
            self.assertEqual(env['GIT_CONFIG_VALUE_0'],'')

    def test_incomplete_configuration_is_refused(self):
        env=os.environ.copy()
        env.update(GIT_CONFIG_COUNT='1',GIT_CONFIG_KEY_0='n1.empty')
        env.pop('GIT_CONFIG_VALUE_0',None)
        with self.assertRaisesRegex(ValueError,'incomplete'):
            preserve_git_config(Path.cwd(),env)


if __name__=='__main__':
    unittest.main()
