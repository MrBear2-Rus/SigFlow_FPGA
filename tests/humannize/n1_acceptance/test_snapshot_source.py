"""Exercise dirty-source reconstruction and refusal of corrupted snapshot evidence."""
import subprocess
import tempfile
import unittest
from pathlib import Path

from snapshot_source import capture, verify


class SnapshotTests(unittest.TestCase):
    def test_dirty_deleted_untracked_and_ignored_vendor_bytes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            repo = root / 'repo'
            repo.mkdir()
            def git(*args):
                subprocess.run(['git', '-C', str(repo), *args], check=True,
                               capture_output=True)
            git('init', '-q')
            (repo / 'main').mkdir()
            (repo / 'main/a.cpp').write_bytes(b'old\r\n')
            (repo / 'deleted.txt').write_bytes(b'delete me')
            (repo / '.gitignore').write_text('3rd/\n', encoding='utf-8')
            git('add', '.')
            git('-c', 'user.name=Snapshot Test', '-c', 'user.email=snapshot@example.invalid',
                'commit', '-qm', 'fixture')
            (repo / 'main/a.cpp').write_bytes(b'dirty\r\n')
            (repo / 'deleted.txt').unlink()
            (repo / 'main/new.h').write_bytes(b'untracked header')
            (repo / 'unrelated.iso').write_bytes(b'not a build input')
            (repo / '3rd').mkdir()
            (repo / '3rd/vendor.h').write_bytes(b'ignored vendor')
            output = root / 'snapshot'
            manifest = capture(repo, output)
            verify(output)
            self.assertEqual((output / 'source/main/a.cpp').read_bytes(), b'dirty\r\n')
            self.assertEqual((output / 'source/main/new.h').read_bytes(), b'untracked header')
            self.assertEqual((output / 'source/3rd/vendor.h').read_bytes(), b'ignored vendor')
            self.assertFalse((output / 'source/deleted.txt').exists())
            self.assertIn('deleted.txt', manifest['deleted_tracked'])
            self.assertIn('unrelated.iso', manifest['omitted_untracked_paths'])
            with self.assertRaises(FileExistsError):
                capture(repo, output)
            injected = output / 'source/main/injected.cpp'
            injected.write_bytes(b'new unrecorded source')
            with self.assertRaisesRegex(RuntimeError, 'file set mismatch'):
                verify(output)
            injected.unlink()
            (output / 'source/main/a.cpp').write_bytes(b'corrupted')
            with self.assertRaisesRegex(RuntimeError, 'digest mismatch'):
                verify(output)
            self.assertEqual((repo / 'main/a.cpp').read_bytes(), b'dirty\r\n')


if __name__ == '__main__':
    unittest.main()
