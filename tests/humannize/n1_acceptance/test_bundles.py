"""Validate the committed N1 candidate acceptance bundles.

This is intentionally separate from the generator: it re-reads the JSON and
artifacts from disk, so a stale or hand-edited bundle is caught.
"""
import hashlib
import json
import sys
import unittest
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
BUNDLES = Path(__file__).resolve().parent / 'bundles'
sys.path.insert(0, str(ROOT / 'tests/humannize/acceptance'))
from validator import validate  # noqa: E402

TASKS = ('N1-T01', 'N1-T02', 'N1-T03', 'N1-T04', 'N1-T05')
NOW = datetime(2026, 12, 31, tzinfo=timezone.utc)


class BundleTests(unittest.TestCase):
    def test_t04_declares_at_least_four_negative_classes(self):
        bundle = json.loads((BUNDLES / 'N1-T04' / 'bundle.json').read_text(encoding='utf-8'))
        classes = bundle.get('negative_classes', [])
        self.assertGreaterEqual(len(classes), 4)
        for item in classes:
            self.assertTrue(item.get('class'))
            self.assertIn(item.get('covered_by'), {case['id'] for case in bundle['cases']})

    def test_internal_skips_are_disclosed_not_counted(self):
        for task in TASKS:
            bundle = json.loads((BUNDLES / task / 'bundle.json').read_text(encoding='utf-8'))
            case_ids = {case['id'] for case in bundle['cases']}
            for run in bundle.get('direct_runs', []):
                if run.get('skipped'):
                    self.assertTrue(bundle.get('known_skips'),
                                    f'{task}/{run["label"]} skipped without disclosure')
            for skip in bundle.get('known_skips', []):
                self.assertTrue(skip['line'].startswith('SKIP '), skip)
                self.assertNotIn(skip['test'], case_ids,
                                 'a skipped internal case must not be a passed CTest case id')

    def test_each_task_bundle_is_present_and_valid(self):
        for task in TASKS:
            bundle_dir = BUNDLES / task
            with self.subTest(task=task):
                bundle = json.loads((bundle_dir / 'bundle.json').read_text(encoding='utf-8'))
                self.assertEqual(bundle['task_id'], task)
                self.assertEqual(bundle['approval']['status'], 'candidate')
                self.assertIsNone(bundle['approved_by'])
                self.assertEqual(bundle['exit_code'], 0)
                self.assertTrue(bundle['cases'])
                self.assertTrue(validate(bundle, bundle_dir, now=NOW))
                # The domain digests are reproducible from the committed manifests.
                for name, key in (('source-manifest.txt', 'source_digest'),
                                  ('input-manifest.txt', 'input_digest'),
                                  ('contract-manifest.txt', 'contract_digest'),
                                  ('oracle-manifest.txt', 'oracle_digest'),
                                  ('build-manifest.txt', 'build_digest'),
                                  ('tool-manifest.txt', 'tool_digest')):
                    digest = hashlib.sha256((bundle_dir / name).read_bytes()).hexdigest()
                    if key == 'oracle_digest':
                        self.assertEqual(bundle['approval'][key], digest)
                    else:
                        self.assertEqual(bundle[key], digest)


if __name__ == '__main__':
    unittest.main()
