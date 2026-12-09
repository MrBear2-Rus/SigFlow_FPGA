"""Scope checks for the synthetic reference used by the L4 acceptance fixture."""

import hashlib
from pathlib import Path
import tempfile
import unittest

from fixtures.l4_full_adder.run import ISSUE_ID, synthetic_provider
from sigflow_teaching_core.host.acceptance_support import RunFailure
from sigflow_teaching_core.runtime.gateway_session import SessionBinding


class L4FullAdderFixtureTests(unittest.TestCase):
    def test_synthetic_material_is_scoped_to_the_observed_fault_revision(self):
        fault = dict(real_core=True, real_verilator=True, corrected=False,
                     project_id='full-adder', revision='fault-revision',
                     samples=[dict(inputs='011', expected='10', observed='00')])
        binding = SessionBinding('instance', 'session', 'learner', 'full-adder', 'fault-revision',
                                 'snapshot', 'job', 'job-report', ISSUE_ID)
        with tempfile.TemporaryDirectory() as work:
            directory = Path(work)
            provider = synthetic_provider(directory / 'materials', fault)
            material = provider(binding)
            self.assertTrue(material.content.startswith('合成测试材料'))
            self.assertEqual(material.sha256, hashlib.sha256(material.content.encode('utf-8')).hexdigest())
            self.assertEqual(len(set(material.reviewers)), 2)
            from dataclasses import replace
            for other in (replace(binding, revision='fixed-revision'),
                          replace(binding, project_id='different-project'),
                          replace(binding, issue_id='different-issue')):
                with self.subTest(binding=other), self.assertRaisesRegex(ValueError, 'reference_material_unavailable'):
                    provider(other)
            with self.assertRaises(RunFailure):
                synthetic_provider(directory / 'corrected', fault | {'corrected': True})
            with self.assertRaises(RunFailure):
                synthetic_provider(directory / 'unverified', fault | {'real_verilator': False})


if __name__ == '__main__':
    unittest.main()
