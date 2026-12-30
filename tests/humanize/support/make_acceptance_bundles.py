"""Build N1 acceptance-evidence bundles from commands actually run in this round.

The bundle is a *candidate* (approval.status == "candidate"): approved_by is null
until an independent reviewer actually approves it. It
must not be used to mark N1-T06 DONE.

Usage:
    python tests/humanize/support/make_acceptance_bundles.py --output build-n1-fresh-proof/bundles

Every bundle records:
  * the exact argv/cwd and real exit code of a CTest run;
  * source/build/tool/input/contract/oracle manifests with file SHA-256 values;
  * the CTest JUnit cases (one verdict per case);
  * SHA-256 for every artifact, in bundle.json.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
BUNDLE_ROOT: Path
ACCEPTANCE = ROOT / 'tests/humanize/acceptance'
BUILD = ROOT / 'build-n1-fresh-proof'
sys.path.insert(0, str(ACCEPTANCE))
from validator import validate  # noqa: E402
sys.path.insert(0, str(ROOT / 'tests/humanize/n1_acceptance'))
from git_config_environment import preserve_git_config  # noqa: E402

TASKS = {
    'N1-T01': {
        'regex': r'^he9_n1_01_',
        'source': [
            'tests/humanize/n1_acceptance/capture_compiler_deps.py',
            'tests/humanize/n1_acceptance/test_capture_compiler_deps.py',
            'tests/humanize/support/rebuild_baseline.py',
            'tests/contract/CMakeLists.txt',
        ],
        'input': [
            'tests/humanize/n1_baseline/manifest.json',
            'tests/humanize/n1_baseline/manifest-sha256.txt',
        ],
        'contract': [
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/acceptance/validator.py',
        ],
        'oracle': [
            'tests/humanize/n1_baseline/manifest.json',
            'tests/humanize/n1_baseline/manifest-sha256.txt',
        ],
        'build': [
            'build-n1-fresh-proof/CMakeCache.txt',
            'build-n1-fresh-proof/tests/contract/CTestTestfile.cmake',
        ],
    },
    'N1-T02': {
        'regex': r'^he9_n1_02_',
        'source': [
            'contracts/pro-agent/v1/families.json',
            'contracts/pro-agent/v1/README.md',
            'contracts/pro-agent/v1/context.schema.json',
            'contracts/pro-agent/v1/problem.schema.json',
            'contracts/pro-agent/v1/evidence.schema.json',
            'contracts/pro-agent/v1/claim.schema.json',
            'tests/humanize/n1_acceptance/schema_parity.cpp',
            'tests/humanize/n1_acceptance/test_contract_drafts.py',
            'tests/contract/CMakeLists.txt',
        ],
        'input': [
            'contracts/pro-agent/v1/golden.json',
            'contracts/pro-agent/v1/subset_golden.json',
            'contracts/pro-agent/v1/scope_golden.json',
        ],
        'contract': [
            'contracts/pro-agent/v1/families.json',
            'contracts/pro-agent/v1/context.schema.json',
            'contracts/pro-agent/v1/problem.schema.json',
            'contracts/pro-agent/v1/evidence.schema.json',
            'contracts/pro-agent/v1/claim.schema.json',
            'tests/humanize/acceptance/manifest.schema.json',
        ],
        'oracle': [
            'contracts/pro-agent/v1/golden.json',
            'contracts/pro-agent/v1/scope_golden.json',
        ],
        'build': [
            'build-n1-fresh-proof/tests/contract/he9_n1_02_schema_parity.exe',
            'build-n1-fresh-proof/tests/contract/CTestTestfile.cmake',
        ],
    },
    'N1-T03': {
        'regex': r'^he9_n1_03_',
        'source': [
            'tests/humanize/opentitan/lint_uart_core.ps1',
            'tests/humanize/opentitan/lint_uart_top.ps1',
            'tests/humanize/opentitan/check_top_dependencies.py',
            'tests/humanize/opentitan/slang_uart_probe.cpp',
            'tests/humanize/opentitan/test_slang_and_uart_probes.py',
            'tests/humanize/opentitan/uart_core_sim_wrap.sv',
            'tests/humanize/opentitan/uart_core_tx_sim_tb.cpp',
            'tests/humanize/opentitan/run_uart_tx_sim.ps1',
            'tests/humanize/opentitan/frontend_status.json',
            'tests/humanize/opentitan/README.md',
            'tests/contract/CMakeLists.txt',
        ],
        'input': [
            'tests/humanize/opentitan/uart_core_input_hashes.json',
            'tests/humanize/opentitan/uart_top_dependencies.json',
            'build-n1-opentitan/LICENSE',
            'build-n1-opentitan/NOTICE',
        ],
        'contract': [
            'contracts/verification/v1/revision.schema.json',
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/opentitan/frontend_status.json',
        ],
        'oracle': [
            'tests/humanize/opentitan/uart_core_input_hashes.json',
            'tests/humanize/opentitan/uart_top_dependencies.json',
            'tests/humanize/opentitan/tx_oracle_draft.md',
            'build-n1-opentitan/LICENSE',
            'build-n1-opentitan/NOTICE',
        ],
        'build': [
            'build-n1-fresh-proof/CMakeCache.txt',
            'build-n1-fresh-proof/tests/contract/he9_n1_03_slang_probe.exe',
            'build-n1-fresh-proof/tests/contract/CTestTestfile.cmake',
        ],
    },
    'N1-T04': {
        'regex': r'^he9_n1_04_',
        'source': [
            'CMakeLists.txt',
            'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/src/engine.cpp',
            'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/run-acceptance.ps1',
            'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/differential/diff_runner.py',
            'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/u2_draft_experience_test.cpp',
            'Lab_Bear2/RTL_Viewer_Bear2/tools/graph-edit-cpp/tests/transaction_test.cpp',
            'Lab_Bear2/RTL_Viewer_Bear2/docs/single-graph/M5_M6_ACCEPTANCE.md',
            'Lab_Bear2/RTL_Viewer_Bear2/docs/single-graph/M7_M8_STATUS.md',
            'tests/humanize/n1_acceptance/test_configure_failure.py',
            'tests/humanize/n1_acceptance/test_runner_contract.py',
        ],
        'input': [
            'contracts/pro-agent/v1/claim.schema.json',
            'contracts/pro-agent/v1/evidence.schema.json',
        ],
        'contract': [
            'contracts/pro-agent/v1/claim.schema.json',
            'contracts/pro-agent/v1/evidence.schema.json',
            'tests/humanize/acceptance/manifest.schema.json',
        ],
        'oracle': [
            'contracts/pro-agent/v1/claim.schema.json',
        ],
        'build': [
            'build-n1-fresh-proof/graph-edit-cli.exe',
            'build-n1-fresh-proof/graph-edit-codec-test.exe',
            'build-n1-fresh-proof/graph-edit-u2_draft_experience_test.exe',
            'build-n1-fresh-proof/graph-edit-transaction-test.exe',
            'build-n1-fresh-proof/tests/contract/CTestTestfile.cmake',
        ],
        'negative_classes': [
            {
                'class': 'expandable-candidate-does-not-claim-equivalence',
                'covered_by': 'he9_n1_04_draft_behavior',
                'assertion': 'draft verification: no equivalence claim / assurance=unverified / scope=elaboration_only',
            },
            {
                'class': 'configure-failure-stays-nonzero',
                'covered_by': 'he9_n1_04_configure_failure',
                'assertion': 'invalid generator exits non-zero, prints SUMMARY acceptance FAILED, and never enters build',
            },
            {
                'class': 'legacy-equivalent-downgraded',
                'covered_by': 'he9_n1_04_draft_behavior',
                'assertion': 'legacy receipt: no promoted equivalence / legacy_equivalent retained / assurance=legacy_unverified',
            },
            {
                'class': 'stale-token-or-external-source-refused',
                'covered_by': 'he9_n1_04_draft_behavior',
                'assertion': 'changed source is refused and a commit with a stale token is refused',
            },
        ],
        # Direct stdout is captured because CTest suppresses passing-test output;
        # this is where an internal SKIP (if any) becomes visible.
        'direct': [
            ('u2_draft_experience_test',
             ['build-n1-fresh-proof/graph-edit-u2_draft_experience_test.exe']),
            ('transaction_test',
             ['build-n1-fresh-proof/graph-edit-transaction-test.exe']),
            ('codec_test',
             ['build-n1-fresh-proof/graph-edit-codec-test.exe']),
            ('u2_layers_test',
             ['build-n1-fresh-proof/graph-edit-u2_layers_test.exe']),
            ('u2_types_test',
             ['build-n1-fresh-proof/graph-edit-u2_types_test.exe']),
            ('u2_behavior_test',
             ['build-n1-fresh-proof/graph-edit-u2_behavior_test.exe']),
            ('u2_identity_test',
             ['build-n1-fresh-proof/graph-edit-u2_identity_test.exe']),
            ('u2_store_test',
             ['build-n1-fresh-proof/graph-edit-u2_store_test.exe']),
            ('u2_invariants_test',
             ['build-n1-fresh-proof/graph-edit-u2_invariants_test.exe']),
            ('u2_component_test',
             ['build-n1-fresh-proof/graph-edit-u2_component_test.exe']),
            ('u2_session_e2e_test',
             ['build-n1-fresh-proof/graph-edit-u2_session_e2e_test.exe']),
            ('u2_behavior_ast_test',
             ['build-n1-fresh-proof/graph-edit-u2_behavior_ast_test.exe']),
            ('u2_yosys_reference_test',
             ['build-n1-fresh-proof/graph-edit-u2_yosys_reference_test.exe']),
            ('u2_library_test',
             ['build-n1-fresh-proof/graph-edit-u2_library_test.exe']),
            ('u2_component_library_e2e_test',
             ['build-n1-fresh-proof/graph-edit-u2_component_library_e2e_test.exe']),
        ],
    },
    'N1-T05': {
        # The bundle-validation test reads bundles/N1-T05/bundle.json, so it
        # cannot run while this bundle is being (re)generated.  It is registered
        # as a separate CTest and run after generation; the validator unit test
        # is the in-bundle case here.
        'regex': r'^he9_n1_05_bundle_checks$',
        'source': [
            'tests/humanize/acceptance/validator.py',
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/acceptance/test_validator.py',
            'tests/humanize/acceptance/entrypoints.md',
            'tests/humanize/acceptance/README.md',
            'tests/humanize/support/make_acceptance_bundles.py',
            'tests/humanize/n1_acceptance/test_bundles.py',
            'tests/contract/CMakeLists.txt',
            'contracts/edu-agent/v1/schemas/grant.schema.json',
            'contracts/verification/v1/artifact.schema.json',
            'contracts/verification/v1/error.schema.json',
        ],
        'input': [
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/acceptance/entrypoints.md',
        ],
        'contract': [
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/acceptance/validator.py',
            'contracts/edu-agent/v1/schemas/grant.schema.json',
            'contracts/verification/v1/artifact.schema.json',
            'contracts/verification/v1/error.schema.json',
        ],
        'oracle': [
            'tests/humanize/acceptance/manifest.schema.json',
            'tests/humanize/acceptance/validator.py',
        ],
        'build': [
            'build-n1-fresh-proof/CMakeCache.txt',
            'build-n1-fresh-proof/tests/contract/CTestTestfile.cmake',
        ],
    },
}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def manifest_text(paths):
    lines = []
    for relative in sorted(paths):
        path = ROOT / relative
        if not path.is_file():
            raise SystemExit('missing manifest input: ' + relative)
        lines.append(f'{sha256_file(path)}  {relative}')
    return '\n'.join(lines) + '\n'


def digest_text(text: str) -> str:
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def write_text(bundle_dir: Path, name: str, text: str) -> Path:
    path = bundle_dir / name
    path.write_text(text, encoding='utf-8', newline='\n')
    return path


def tool_line(argv):
    try:
        result = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True,
                                encoding='utf-8', errors='replace', timeout=60)
        first = (result.stdout or result.stderr).strip().splitlines()
        return first[0] if first else f'<no output; exit {result.returncode}>'
    except Exception as exc:  # pragma: no cover - diagnostic path
        return f'<failed: {exc}>'


def tool_manifest():
    powershell = shutil.which('pwsh') or shutil.which('powershell') or ''
    cache = (BUILD / 'CMakeCache.txt').read_text(encoding='utf-8', errors='replace')
    cxx = ''
    for line in cache.splitlines():
        if line.startswith('CMAKE_CXX_COMPILER:') or line.startswith('CMAKE_CXX_COMPILER:'):
            cxx = line.split('=', 1)[1]
    lines = [
        'cmake: ' + tool_line(['cmake', '--version']),
        'ctest: ' + tool_line(['ctest', '--version']),
        'python: ' + tool_line([sys.executable, '--version']),
        'powershell: ' + (tool_line([powershell, '-NoProfile', '-Command',
                                     '$PSVersionTable.PSVersion.ToString()'])
                          if powershell else '<not found>'),
        'cxx: ' + (tool_line([cxx, '--version']) if cxx else '<not recorded>'),
        'verilator: ' + tool_line([
            str(ROOT / 'external/fpga-tools/runtime/verilator/bin/verilator_bin.exe'),
            '--version']),
        'git: ' + tool_line(['git', '--version']),
    ]
    return '\n'.join(lines) + '\n'


def parse_junit(path: Path):
    tree = ET.parse(path)
    cases = []
    for case in tree.iter('testcase'):
        name = case.get('name') or case.get('classname') or 'unnamed'
        failed = case.find('failure') is not None or case.find('error') is not None
        skipped = case.find('skipped') is not None
        status = 'passed' if not (failed or skipped) else ('skipped' if skipped else 'failed')
        cases.append({'id': name, 'status': status, 'assertions': 1})
    return cases


def build_bundle(task: str, spec: dict, now: datetime) -> dict:
    if task not in TASKS:
        raise ValueError('unknown task: ' + task)
    bundle_dir = BUNDLE_ROOT / task
    bundle_dir.resolve().relative_to(BUNDLE_ROOT.resolve())
    bundle_dir.mkdir(parents=True, exist_ok=False)

    source_text = manifest_text(spec['source'])
    input_text = manifest_text(spec['input'])
    contract_text = manifest_text(spec['contract'])
    oracle_text = manifest_text(spec['oracle'])
    build_text = manifest_text(spec['build'])
    tools_text = tool_manifest()

    write_text(bundle_dir, 'source-manifest.txt', source_text)
    write_text(bundle_dir, 'input-manifest.txt', input_text)
    write_text(bundle_dir, 'contract-manifest.txt', contract_text)
    write_text(bundle_dir, 'oracle-manifest.txt', oracle_text)
    write_text(bundle_dir, 'build-manifest.txt', build_text)
    write_text(bundle_dir, 'tool-manifest.txt', tools_text)

    junit = bundle_dir / 'junit.xml'
    argv = [
        'ctest', '--test-dir', 'build-n1-fresh-proof', '-R', spec['regex'],
        '--output-on-failure', '--output-junit', str(junit),
    ]
    result = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True,
                            encoding='utf-8', errors='replace', timeout=1800,
                            env=preserve_git_config(ROOT))
    command_text = f'$ {" ".join(argv)}\n[exit {result.returncode}]\n'
    command_text += result.stdout
    if result.stderr:
        command_text += '\n[stderr]\n' + result.stderr
    write_text(bundle_dir, 'command.log', command_text)

    direct_runs = []
    known_skips = []
    direct_env = preserve_git_config(ROOT)
    short_tmp = BUILD / 't'
    short_tmp.mkdir(parents=True, exist_ok=True)
    direct_env['TEMP'] = str(short_tmp)
    direct_env['TMP'] = str(short_tmp)
    direct_env['PATH'] = os.pathsep.join([
        str(BUILD),
        r'E:\download\x86_64-12.2.0-release-posix-seh-rt_v10-rev0\mingw64\bin',
        str(ROOT / 'external/fpga-tools/runtime/yosys/bin'),
        direct_env.get('PATH', ''),
    ])
    for label, direct_argv in spec.get('direct', []):
        direct_result = subprocess.run(
            [str(ROOT / direct_argv[0])] + direct_argv[1:], cwd=ROOT,
            capture_output=True, text=True, encoding='utf-8', errors='replace',
            timeout=600, env=direct_env)
        log_name = f'{label}.log'
        direct_text = f'$ {direct_argv[0]}\n[exit {direct_result.returncode}]\n'
        direct_text += direct_result.stdout
        if direct_result.stderr:
            direct_text += '\n[stderr]\n' + direct_result.stderr
        write_text(bundle_dir, log_name, direct_text)
        direct_runs.append({
            'label': label,
            'argv': direct_argv,
            'exit_code': direct_result.returncode,
            'log': log_name,
            'sha256': sha256_file(bundle_dir / log_name),
            'skipped': sum(1 for line in direct_result.stdout.splitlines()
                           if line.startswith('SKIP ')),
        })
        for line in direct_result.stdout.splitlines():
            if line.startswith('SKIP '):
                known_skips.append({'test': label, 'line': line.strip()})
        if direct_result.returncode != 0:
            raise SystemExit(f'direct test failed: {label} exit {direct_result.returncode}')

    cases = parse_junit(junit) if junit.is_file() else []
    bundle = {
        'schema_version': 'sigflow.acceptance.v0',
        'task_id': task,
        'requested_by': 'n1-execution-agent',
        'approved_by': None,
        'approval': {
            'status': 'candidate',
            'base_source_digest': digest_text(source_text),
            'contract_digest': digest_text(contract_text),
            'oracle_digest': digest_text(oracle_text),
            'approved_at': None,
            'expires_at': None,
        },
        'approval_note': ('Candidate evidence only. approved_by is null pending '
                          'independent reviewer; no signature exists. N1-T06 remains unsigned.'),
        'oracle_paths': spec['oracle'],
        'source_digest': digest_text(source_text),
        'build_digest': digest_text(build_text),
        'tool_digest': digest_text(tools_text),
        'input_digest': digest_text(input_text),
        'contract_digest': digest_text(contract_text),
        'cwd': str(ROOT),
        'argv': argv,
        'exit_code': result.returncode,
        'cases': cases,
        'negative_classes': spec.get('negative_classes', []),
        'direct_runs': direct_runs,
        'known_skips': known_skips,
        'artifacts': [],
        'assertion_unit': 'ctest-test-verdict',
        'notes': ('Each case is one CTest verdict (assertions=1); internal assertion '
                  'counts and full output are in command.log/junit.xml. '
                  'known_skips records internal SKIP lines found in direct test stdout; '
                  'a skipped internal case is not counted as a passed case.'),
    }
    artifacts = []
    for path in sorted(bundle_dir.iterdir()):
        if path.name == 'bundle.json' or not path.is_file():
            continue
        artifacts.append({'path': path.name, 'sha256': sha256_file(path)})
    bundle['artifacts'] = artifacts
    bundle_path = bundle_dir / 'bundle.json'
    bundle_path.write_text(json.dumps(bundle, indent=2, ensure_ascii=False) + '\n',
                           encoding='utf-8', newline='\n')

    # Validate against the bundle directory as the controlled root.
    validate(bundle, bundle_dir, now=now)
    return {
        'task_id': task,
        'bundle': str(bundle_path.relative_to(ROOT)),
        'exit_code': result.returncode,
        'cases': len(cases),
        'argv': argv,
    }


def main() -> int:
    global BUNDLE_ROOT
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', required=True, help='New, empty destination for this attempt')
    args = parser.parse_args()
    BUNDLE_ROOT = Path(args.output).resolve()
    BUNDLE_ROOT.mkdir(parents=True, exist_ok=False)
    now = datetime.now(timezone.utc)
    summary = []
    for task, spec in TASKS.items():
        print(f'[bundle] {task} ...', flush=True)
        summary.append(build_bundle(task, spec, now))
    lines = ['# N1 acceptance bundles (candidate evidence)', '',
             f'Generated: {now.isoformat()}', '',
             'These are candidate bundles: `approval.status == "candidate"`. '
             'They pass the local validator but are **not** independently approved '
             'and do not make N1-T06 DONE.', '',
             '| Task | Bundle | Exit | CTest cases |', '|---|---|---|---|']
    for item in summary:
        lines.append(f"| {item['task_id']} | `{item['bundle']}` | {item['exit_code']} | {item['cases']} |")
    lines += ['', 'Each bundle records the exact `argv`, cwd, real exit code, JUnit cases, '
              'and SHA-256 for every artifact. The manifests list the files whose hashes '
              'produce the four domain digests.', '']
    (BUNDLE_ROOT / 'README.md').write_text('\n'.join(lines), encoding='utf-8', newline='\n')
    (BUNDLE_ROOT / 'index.json').write_text(
        json.dumps({'schema_version': 'sigflow.n1.bundle-index/1',
                    'generated_at': now.isoformat(),
                    'status': 'candidate-not-approved',
                    'items': summary}, indent=2, ensure_ascii=False) + '\n',
        encoding='utf-8', newline='\n')
    for item in summary:
        print(f"{item['task_id']}: {item['cases']} cases, exit {item['exit_code']}")
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
