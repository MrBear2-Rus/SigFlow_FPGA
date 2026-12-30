"""Prepare (but do not sign) the N1/G1 gate record.

The generated n1.json is explicitly PENDING independent review and human
signature.  It must not be used to mark N1-T06 DONE.
"""
from __future__ import annotations

import hashlib
import json
import re
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
REPLAYS = HERE / 'replays'
BUILD = ROOT / 'build-n1-fresh-proof'
BUNDLES = ROOT / 'tests/humannize/n1_acceptance/bundles'
sys.path.insert(0, str(ROOT / 'tests/humannize/acceptance'))
from validator import validate  # noqa: E402
sys.path.insert(0, str(ROOT / 'tests/humannize/n1_acceptance'))
from git_config_environment import preserve_git_config

TASKS = ('N1-T01', 'N1-T02', 'N1-T03', 'N1-T04', 'N1-T05')
PROTECTED = ('build-local', 'tests/humannize/n1_baseline')
THIS_ROUND = [
    'CMakeLists.txt',
    'tests/contract/CMakeLists.txt',
    'tests/humannize/n1_acceptance/test_configure_failure.py',
    'tests/humannize/n1_acceptance/test_runner_contract.py',
    'tests/humannize/n1_acceptance/test_bundles.py',
    'tests/humannize/n1_acceptance/make_acceptance_bundles.py',
    'tests/humannize/n1_acceptance/bundles/',
    'tests/humannize/acceptance/manifest.schema.json',
    'tests/humannize/acceptance/validator.py',
    'tests/humannize/acceptance/test_validator.py',
    'tests/humannize/acceptance/entrypoints.md',
    'tests/humannize/acceptance/README.md',
    'tests/humannize/opentitan/slang_uart_probe.cpp',
    'tests/humannize/opentitan/test_slang_and_uart_probes.py',
    'tests/humannize/opentitan/uart_core_sim_wrap.sv',
    'tests/humannize/opentitan/uart_core_tx_sim_tb.cpp',
    'tests/humannize/opentitan/run_uart_tx_sim.ps1',
    'tests/humannize/opentitan/frontend_status.json',
    'tests/humannize/opentitan/README.md',
    'contracts/pro-agent/v1/families.json',
    'contracts/pro-agent/v1/README.md',
    'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/run-acceptance.ps1',
    'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/differential/diff_runner.py',
    'Lab_Bear2/RTL_Viewer_Bear2/docs/single-graph/M5_M6_ACCEPTANCE.md',
    'Lab_Bear2/RTL_Viewer_Bear2/docs/single-graph/M7_M8_STATUS.md',
    'tests/humannize/gates/',
    # Documentation-governance fixes needed to make validate_docs.py pass:
    # dead links were converted to historical code names, the renderer probe
    # was made count-dynamic, and the registry was advanced to REVIEW.
    'doc/TraceBridge/task.md',
    'docs/SigFlow-冗余代码与优化建议.md',
    'IDEA/05-九阶段行动纲领/Task-Registry.json',
    'IDEA/05-九阶段行动纲领/Phase-01.md',
    'IDEA/05-九阶段行动纲领/Task-Backlog.md',
    'IDEA/05-九阶段行动纲领/Dependency-Graph.md',
    'IDEA/05-九阶段行动纲领/Legacy-Task-Mapping.md',
    'IDEA/08-文档治理/tools/validate_docs.py',
    'IDEA/08-文档治理/evidence/quality-report.json',
]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(argv, cwd=ROOT, timeout=300):
    result = subprocess.run(argv, cwd=cwd, capture_output=True, text=True,
                            encoding='utf-8', errors='replace', timeout=timeout,
                            env=preserve_git_config(cwd))
    return result


def verify_baseline():
    root = ROOT / 'tests/humannize/n1_baseline'
    checked = 0
    bad = []
    for line in (root / 'manifest-sha256.txt').read_text(
            encoding='utf-8', errors='replace').splitlines():
        if not line or line.startswith('#'):
            continue
        match = re.match(r'^([0-9a-f]{64})\s+(\d+)\s+(.+)$', line)
        if not match:
            bad.append('unparsed: ' + line[:80])
            continue
        expected, _size, relative = match.groups()
        path = root / relative
        checked += 1
        if not path.is_file():
            bad.append('missing: ' + relative)
        elif sha256(path) != expected:
            bad.append('hash: ' + relative)
    return checked, bad


def main() -> int:
    REPLAYS.mkdir(parents=True, exist_ok=True)
    now = datetime.now(timezone.utc)

    show = run(['ctest', '--test-dir', 'build-n1-fresh-proof',
                '--show-only=json-v1', '-R', '^he9_n1_'])
    show_path = REPLAYS / 'show-only-n1.json'
    show_path.write_text(show.stdout, encoding='utf-8', newline='\n')
    tests = json.loads(show.stdout).get('tests', [])
    names = [item.get('name') for item in tests]

    checked, bad = verify_baseline()
    baseline_log = REPLAYS / 'baseline-verify.log'
    baseline_log.write_text(
        f'command: python tests/humannize/gates/make_gate.py (baseline verify)\n'
        f'checked={checked} bad={len(bad)}\n' + '\n'.join(bad) + '\n',
        encoding='utf-8', newline='\n')

    success = run(['ctest', '--test-dir', 'build-n1-fresh-proof',
                   '-R', '^he9_n1_02_schema_parity$', '--output-on-failure'])
    success_path = REPLAYS / 'replay-success.log'
    success_path.write_text(
        '$ ctest --test-dir build-n1-fresh-proof -R ^he9_n1_02_schema_parity$ --output-on-failure\n'
        f'[exit {success.returncode}]\n' + success.stdout + '\n[stderr]\n' + success.stderr,
        encoding='utf-8', newline='\n')

    powershell = shutil.which('pwsh') or shutil.which('powershell')
    reject_tmp = BUILD / 'n1-tmp' / 'gate-reject'
    # Refuse cleanup if a junction or symlink redirects the target outside this build.
    reject_tmp.resolve().relative_to(BUILD.resolve())
    shutil.rmtree(reject_tmp, ignore_errors=True)
    reject = run([powershell, '-NoProfile', '-ExecutionPolicy', 'Bypass',
                  '-File', str(ROOT / 'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/run-acceptance.ps1'),
                  '-BuildDir', str(reject_tmp),
                  '-Gen', 'SIGFLOW_INVALID_GENERATOR_FOR_NEGATIVE_TEST'])
    reject_path = REPLAYS / 'replay-reject.log'
    reject_path.write_text(
        '$ powershell -NoProfile -ExecutionPolicy Bypass -File .../run-acceptance.ps1 '
        '-BuildDir build-n1-fresh-proof/n1-tmp/gate-reject '
        '-Gen SIGFLOW_INVALID_GENERATOR_FOR_NEGATIVE_TEST\n'
        f'[exit {reject.returncode}]\n' + reject.stdout + '\n[stderr]\n' + reject.stderr,
        encoding='utf-8', newline='\n')

    build = run(['cmake', '--build', 'build-n1-fresh-proof',
                 '--target', 'graph-edit-u2_draft_experience_test',
                 'graph-edit-transaction-test', 'he9_n1_02_schema_parity',
                 'he9_n1_03_slang_probe', '-j', '8'], timeout=1800)
    build_path = REPLAYS / 'build.log'
    build_path.write_text(
        '$ cmake --build build-n1-fresh-proof --target graph-edit-u2_draft_experience_test '
        'graph-edit-transaction-test he9_n1_02_schema_parity he9_n1_03_slang_probe -j 8\n'
        f'[exit {build.returncode}]\n' + build.stdout + '\n[stderr]\n' + build.stderr,
        encoding='utf-8', newline='\n')

    full = run(['ctest', '--test-dir', 'build-n1-fresh-proof', '-R', '^he9_n1_',
                '--output-on-failure', '--timeout', '900'], timeout=1200)
    full_path = REPLAYS / 'full-suite.log'
    full_path.write_text(
        '$ ctest --test-dir build-n1-fresh-proof -R ^he9_n1_ --output-on-failure --timeout 900\n'
        f'[exit {full.returncode}]\n' + full.stdout + '\n[stderr]\n' + full.stderr,
        encoding='utf-8', newline='\n')

    bundles = []
    known_skips = []
    t04_negative_classes = []
    for task in TASKS:
        bundle_dir = BUNDLES / task
        bundle = json.loads((bundle_dir / 'bundle.json').read_text(encoding='utf-8'))
        validate(bundle, bundle_dir, now=now)
        known_skips.extend({'task': task, **skip}
                           for skip in bundle.get('known_skips', []))
        if task == 'N1-T04':
            t04_negative_classes = bundle.get('negative_classes', [])
        bundles.append({
            'task_id': task,
            'path': f'tests/humannize/n1_acceptance/bundles/{task}/bundle.json',
            'sha256': sha256(bundle_dir / 'bundle.json'),
            'source_digest': bundle['source_digest'],
            'contract_digest': bundle['contract_digest'],
            'exit_code': bundle['exit_code'],
            'cases': len(bundle['cases']),
            'approval_status': bundle['approval']['status'],
        })

    git_status = run(['git', 'status', '--porcelain'], timeout=120).stdout
    diff_result = run(['git', 'diff', 'HEAD', '--binary'], timeout=120)
    reject_ok = (reject.returncode == 1 and 'SUMMARY acceptance FAILED' in reject.stdout
                 and '==== build rtlviewer' not in reject.stdout
                 and 'SUMMARY acceptance passed' not in reject.stdout)
    not_claimed = [
        'N1-T06 is not DONE',
        'N1-T01..T05 are candidate REVIEW material, not VERIFIED/DONE',
        'no sandbox/OS-isolation claim',
        'no official OpenTitan DV sign-off (uart_core TX probe is a restricted 8N1 1-byte observation)',
        'no UART TX oracle approval',
    ]
    if known_skips:
        not_claimed.append(
            'internal SKIPs are disclosed in known_skips and are not counted as passed cases')
    gate = {
        'schema_version': 'sigflow.n1.gate/1',
        'phase': 'N1',
        'gate': 'G1',
        'status': 'PENDING_INDEPENDENT_REVIEW_AND_HUMAN_SIGNATURE',
        'generated_at': now.isoformat(),
        'generated_by': 'n1-execution-agent',
        'gate_decision': 'NOT_DONE',
        'not_claimed': not_claimed,
        'known_skips': known_skips,
        'source': {
            'head': run(['git', 'rev-parse', 'HEAD']).stdout.strip(),
            'worktree': 'dirty; full source closure not established',
            'tracked_diff_sha256': hashlib.sha256(diff_result.stdout.encode('utf-8')).hexdigest(),
            'tracked_diff_command_exit': diff_result.returncode,
            'source_binding_limit': 'HEAD plus tracked diff digest omits untracked file content; not a reproducible source snapshot',
            'baseline_manifest': 'tests/humannize/n1_baseline/manifest.json',
            'baseline_manifest_sha256': sha256(ROOT / 'tests/humannize/n1_baseline/manifest.json'),
            'baseline_verify': {
                'command': 'python tests/humannize/gates/make_gate.py (baseline verify)',
                'checked': checked,
                'bad': len(bad),
                'result': 'PASS' if not bad else 'FAIL',
                'log': 'tests/humannize/gates/replays/baseline-verify.log',
            },
        },
        'test_targets': {
            'command': 'ctest --test-dir build-n1-fresh-proof --show-only=json-v1 -R "^he9_n1_"',
            'exit_code': show.returncode,
            'count': len(names),
            'names': names,
            'show_only_json': 'tests/humannize/gates/replays/show-only-n1.json',
            'show_only_sha256': sha256(show_path),
        },
        'acceptance_bundles': {
            'root': 'tests/humannize/n1_acceptance/bundles',
            'status': 'candidate-not-approved',
            'tasks': bundles,
        },
        't04_negative_classes': t04_negative_classes,
        'write_set_check': {
            'protected_paths': list(PROTECTED),
            'forbidden_actions': [
                'git reset --hard', 'git checkout --', 'rewrite build-local/**',
                'rewrite tests/humannize/n1_baseline/**',
            ],
            'baseline_evidence_check': 'PASS' if checked > 0 and not bad else 'FAIL',
            'build_local_check': 'NOT_MEASURED',
            'declared_related_paths': THIS_ROUND,
            'git_status_sha256': hashlib.sha256(git_status.encode('utf-8')).hexdigest(),
            'git_status_entries': len(git_status.splitlines()),
            'result': 'BASELINE_EVIDENCE_MATCH_ONLY' if checked > 0 and not bad else 'BASELINE_EVIDENCE_MISMATCH',
            'note': ('Only files listed in the baseline evidence manifest were compared. '
                     'No before/after build-local measurement or write audit was performed. '
                     'The worktree remains dirty with user changes, which were not reset.'),
        },
        'build': {
            'command': 'cmake --build build-n1-fresh-proof --target graph-edit-u2_draft_experience_test graph-edit-transaction-test he9_n1_02_schema_parity he9_n1_03_slang_probe -j 8',
            'exit_code': build.returncode,
            'log': 'tests/humannize/gates/replays/build.log',
            'log_sha256': sha256(build_path),
        },
        'full_suite': {
            'command': 'ctest --test-dir build-n1-fresh-proof -R "^he9_n1_" --output-on-failure --timeout 900',
            'exit_code': full.returncode,
            'log': 'tests/humannize/gates/replays/full-suite.log',
            'log_sha256': sha256(full_path),
            'tests': len(names),
        },
        'replays': [
            {
                'kind': 'success',
                'command': 'ctest --test-dir build-n1-fresh-proof -R \'^he9_n1_02_schema_parity$\' --output-on-failure',
                'exit_code': success.returncode,
                'expected_exit': 0,
                'log': 'tests/humannize/gates/replays/replay-success.log',
                'log_sha256': sha256(success_path),
                'what_it_replays': 'C++/Python shared golden parity target passes',
            },
            {
                'kind': 'reject',
                'command': 'powershell -NoProfile -ExecutionPolicy Bypass -File .../run-acceptance.ps1 -Gen SIGFLOW_INVALID_GENERATOR_FOR_NEGATIVE_TEST',
                'exit_code': reject.returncode,
                'expected_exit': 1,
                'expected_rejection_observed': reject_ok,
                'log': 'tests/humannize/gates/replays/replay-reject.log',
                'log_sha256': sha256(reject_path),
                'what_it_replays': 'an invalid CMake generator stops the runner before build and stays non-zero',
            },
        ],
        'pending': [
            {
                'id': 'G1-REVIEW',
                'item': 'independent replay of N1-T01..T05 and the four T04 negative classes',
                'owner_role': 'independent reviewer (not the implementer)',
                'status': 'PENDING',
            },
            {
                'id': 'G1-DOMAIN-UART',
                'item': 'UART domain sign-off on the 51-input dependency profile and tx_oracle_draft.md',
                'owner_role': 'UART/OpenTitan domain engineer',
                'status': 'PENDING',
            },
            {
                'id': 'G1-LICENSE',
                'item': 'compliance/legal review of the recorded Apache-2.0 LICENSE/NOTICE hashes',
                'owner_role': 'compliance/legal owner',
                'status': 'PENDING',
            },
            {
                'id': 'G1-SIGN',
                'item': 'human signature of N1-T06; only then may N1-T06 become DONE',
                'owner_role': 'human gate owner',
                'status': 'PENDING',
            },
            {
                'id': 'G1-N2',
                'item': 'close or explicitly defer the Pro execution bypasses, grant enforcement, file lease/N2 work',
                'owner_role': 'N2 control-plane owner',
                'status': 'PENDING',
            },
        ],
    }
    (HERE / 'n1.json').write_text(json.dumps(gate, indent=2, ensure_ascii=False) + '\n',
                                  encoding='utf-8', newline='\n')
    print(f'show-only: {len(names)} tests, exit {show.returncode}')
    print(f'baseline: {checked} checked, {len(bad)} bad')
    print(f'build: exit {build.returncode}')
    print(f'full suite: exit {full.returncode}')
    print(f'success replay: exit {success.returncode}')
    print(f'reject replay: exit {reject.returncode}')
    print(f'bundles: {len(bundles)} validated candidate bundles')
    return 0 if (show.returncode == 0 and names and checked > 0 and not bad
                 and diff_result.returncode == 0 and build.returncode == 0
                 and full.returncode == 0 and success.returncode == 0 and reject_ok) else 1


if __name__ == '__main__':
    raise SystemExit(main())
