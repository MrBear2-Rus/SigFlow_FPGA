"""Challenge dynamic task counts without editing the real registry or validator."""
import copy
import importlib.util
import json
import re
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
GOV = ROOT / 'IDEA/08-文档治理/tools'
REGISTRY = ROOT / 'IDEA/05-九阶段行动纲领/Task-Registry.json'


class RendererTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('renderer_under_test', GOV/'render_plan.py')
        self.renderer = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.renderer)
        self.fixture = json.loads(REGISTRY.read_text(encoding='utf-8'))
        for task in self.fixture['tasks']:
            task.update(status='TODO', owner=None, reviewer=None)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.renderer.PLAN = Path(self.tmp.name)

    def render(self, fixture):
        (self.renderer.PLAN/'Task-Registry.json').write_text(
            json.dumps(fixture, ensure_ascii=False), encoding='utf-8')
        return self.renderer.build()

    def counts(self, rendered):
        line = next(x for x in rendered['Task-Backlog.md'].splitlines()
                    if x.startswith('当前状态：'))
        return {name:int(n) for name,n in re.findall(r'([A-Z_]+)=(\d+)', line)}

    def test_all_todo_and_mixed_states_have_exact_counts(self):
        total = len(self.fixture['tasks'])
        self.assertEqual(self.counts(self.render(self.fixture)), {'TODO':total})
        self.fixture['tasks'][0].update(status='READY', owner='owner-a', reviewer='reviewer-a')
        self.fixture['tasks'][1].update(status='REVIEW', owner='owner-b', reviewer='reviewer-b')
        result = self.render(self.fixture)
        self.assertEqual(self.counts(result), {'TODO':total-2, 'READY':1, 'REVIEW':1})
        self.assertIn('owner-a', result['Phase-01.md'])
        self.assertIn('reviewer-b', result['Phase-01.md'])

    def test_ready_without_reviewer_and_duplicate_id_refused(self):
        bad = copy.deepcopy(self.fixture)
        bad['tasks'][0].update(status='READY', owner='owner-a', reviewer=None)
        with self.assertRaises(AssertionError):
            self.render(bad)
        bad = copy.deepcopy(self.fixture)
        bad['tasks'][1]['id'] = bad['tasks'][0]['id']
        with self.assertRaises(AssertionError):
            self.render(bad)

    def test_cycle_and_hidden_should_dependency_refused(self):
        bad = copy.deepcopy(self.fixture)
        bad['tasks'][0]['dependencies'] = ['N1-T06']
        with self.assertRaises(AssertionError):
            self.render(bad)
        bad = copy.deepcopy(self.fixture)
        optional = next(t['id'] for t in bad['tasks'] if t['scope']=='Should')
        bad['tasks'][0]['dependencies'] = [optional]
        with self.assertRaises(AssertionError):
            self.render(bad)


if __name__ == '__main__':
    unittest.main()
