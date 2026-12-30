"""N1-T03 automated probes for slang C++ API and wrong-tool negative rejection."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
OPENTITAN_DIR = ROOT / 'tests/humannize/opentitan'
# These two .sv files contain macro definitions and are consumed via `include.
# They remain hashed inputs, but are not independent compilation units.
INCLUDE_ONLY_SV = {
    'build-n1-opentitan/hw/ip/prim/rtl/prim_assert.sv',
    'build-n1-opentitan/hw/ip/prim/rtl/prim_flop_macros.sv',
}


def find_powershell() -> str:
    return shutil.which('pwsh') or shutil.which('powershell') or 'powershell'


def find_slang_probe() -> Path:
    candidates = []
    env_bin = os.environ.get('SIGFLOW_SLANG_PROBE_EXE')
    if env_bin:
        candidate = Path(env_bin)
        if not candidate.is_file():
            raise FileNotFoundError('explicit slang probe is missing: ' + env_bin)
        return candidate
    candidates.extend([
        ROOT / 'build-n1-fresh-proof/tests/contract/he9_n1_03_slang_probe.exe',
        ROOT / 'build-n1-fresh-proof/slang_uart_probe.exe',
    ])
    for cand in candidates:
        if cand.exists():
            return cand
    raise FileNotFoundError('he9_n1_03_slang_probe.exe not built')


class OpenTitanSlangAndNegativeTests(unittest.TestCase):
    def test_slang_elaborates_uart_core_and_top_and_rejects_incomplete_sources(self):
        exe = find_slang_probe()
        checkout = ROOT / 'build-n1-opentitan'
        revision = subprocess.run(['git', '-C', str(checkout), 'rev-parse', 'HEAD'],
                                  capture_output=True, text=True, check=True).stdout.strip()
        self.assertEqual(revision, '7f8336f6a507d550e0e745ccbd44fdf7f3de0fa2')
        dirty = subprocess.run(['git', '-C', str(checkout), 'status', '--porcelain',
                                '--untracked-files=all'], capture_output=True, text=True, check=True)
        self.assertEqual(dirty.stdout.strip(), '', 'fixed UART checkout is modified')
        locked = subprocess.run([sys.executable, str(OPENTITAN_DIR/'check_top_dependencies.py'),
                                 '--inputs-only'], cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(locked.returncode, 0, locked.stdout + locked.stderr)
        core_files = [
            'build-n1-opentitan/hw/ip/prim/rtl/prim_util_pkg.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_count_pkg.sv',
            'build-n1-opentitan/hw/ip/uart/rtl/uart_reg_pkg.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_cdc_rand_delay.sv',
            'build-n1-opentitan/hw/ip/prim_generic/rtl/prim_flop.sv',
            'build-n1-opentitan/hw/ip/prim_generic/rtl/prim_flop_2sync.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_count.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_fifo_sync_cnt.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_fifo_sync.sv',
            'build-n1-opentitan/hw/ip/prim/rtl/prim_intr_hw.sv',
            'build-n1-opentitan/hw/ip/uart/rtl/uart_rx.sv',
            'build-n1-opentitan/hw/ip/uart/rtl/uart_tx.sv',
            'build-n1-opentitan/hw/ip/uart/rtl/uart_core.sv',
        ]
        core_res = subprocess.run(
            [str(exe), '--top', 'uart_core', '-DSYNTHESIS',
             '-Ibuild-n1-opentitan/hw/ip/prim/rtl', *core_files],
            cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace',
            timeout=120,
        )
        self.assertEqual(core_res.returncode, 0, core_res.stdout + core_res.stderr)
        self.assertIn('top_instances=1', core_res.stdout)
        self.assertIn('ok=true', core_res.stdout)
        self.assertIn('  top: uart_core', core_res.stdout.splitlines())

        top_deps = json.loads((OPENTITAN_DIR / 'uart_top_dependencies.json').read_text(encoding='utf-8'))
        recorded_paths = {item['path'] for item in top_deps['inputs']}
        self.assertTrue(INCLUDE_ONLY_SV <= recorded_paths, 'include-only headers must remain hashed inputs')
        top_sv = [
            item['path'] for item in top_deps['inputs']
            if item['path'].startswith('build-n1-opentitan/')
            and item['path'].endswith(('.sv', '.v'))
            and item['path'] not in INCLUDE_ONLY_SV
        ]
        omitted_sv = {item['path'] for item in top_deps['inputs']
                      if item['path'].startswith('build-n1-opentitan/')
                      and item['path'].endswith(('.sv', '.v'))} - set(top_sv)
        self.assertEqual(omitted_sv, INCLUDE_ONLY_SV)
        top_res = subprocess.run(
            [str(exe), '--top', 'uart', '-DSYNTHESIS',
             '-Ibuild-n1-opentitan/hw/ip/prim/rtl',
             '-Ibuild-n1-opentitan/hw/ip/tlul/rtl',
             '-Ibuild-n1-opentitan/hw/ip/uart/rtl',
             '-Ibuild-n1-opentitan/hw/top_earlgrey/rtl',
             *top_sv],
            cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace',
            timeout=120,
        )
        self.assertEqual(top_res.returncode, 0, top_res.stdout + top_res.stderr)
        self.assertIn('top_instances=1', top_res.stdout)
        self.assertIn('ok=true', top_res.stdout)
        self.assertIn('  top: uart', top_res.stdout.splitlines())

        neg_res = subprocess.run(
            [str(exe), '--top', 'uart_core', '-DSYNTHESIS',
             '-Ibuild-n1-opentitan/hw/ip/prim/rtl',
             'build-n1-opentitan/hw/ip/prim/rtl/prim_util_pkg.sv',
             'build-n1-opentitan/hw/ip/uart/rtl/uart_reg_pkg.sv',
             'build-n1-opentitan/hw/ip/uart/rtl/uart_core.sv'],
            cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace',
            timeout=120,
        )
        self.assertNotEqual(neg_res.returncode, 0, neg_res.stdout + neg_res.stderr)
        self.assertIn('ok=false', neg_res.stdout)

    def test_missing_slang_profile_is_not_silently_skipped(self):
        cmake = shutil.which('cmake')
        self.assertIsNotNone(cmake, 'cmake is required for the N1 profile')
        with tempfile.TemporaryDirectory(prefix='n1-missing-slang-') as folder:
            res = subprocess.run([cmake, '-DSIGFLOW_SLANG_ROOT='+folder, '-P',
                                  str(ROOT/'tests/contract/n1_slang_profile.cmake')],
                                 cwd=ROOT, capture_output=True, text=True)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn('N1-T03 slang profile is missing', res.stdout + res.stderr)

    def test_explicit_missing_slang_probe_does_not_fall_back(self):
        with tempfile.TemporaryDirectory(prefix='n1-missing-probe-') as folder:
            with patch.dict(os.environ, {'SIGFLOW_SLANG_PROBE_EXE':str(Path(folder)/'missing.exe')}):
                with self.assertRaisesRegex(FileNotFoundError, 'explicit slang probe'):
                    find_slang_probe()

    def test_wrong_verilator_binary_is_rejected(self):
        ps = find_powershell()
        res = subprocess.run(
            [ps, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
             str(OPENTITAN_DIR / 'lint_uart_core.ps1'),
             '-Verilator', 'external/fpga-tools/runtime/yosys/bin/yosys.exe'],
            cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace',
            timeout=60,
        )
        self.assertNotEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn('Verilator binary digest mismatch', res.stdout + res.stderr)


if __name__ == '__main__':
    unittest.main()
