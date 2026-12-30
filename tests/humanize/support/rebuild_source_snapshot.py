"""Configure, build and replay the eight N1 baseline tests from an existing source copy.

Same-host replay: original external toolchain/Yosys paths remain prerequisites.
The private application model-embedding flag is explicitly disabled and recorded.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests/humanize/n1_acceptance'))
from snapshot_source import verify  # noqa: E402

TARGETS = ['rtl_project_tests', 'rtl_hierarchy_trace_tests', 'rtl_sim_tests',
           'rtl_seq_sim_tests', 'rtl_p1_wave_tests', 'rtl_sim_gateway_smoke',
           'edu_snapshot_grant_smoke', 'k1_production_tests']
TESTS = TARGETS[:-1] + ['k1_electrical_acceptance']
REGEX = '^(' + '|'.join(TESTS) + ')$'


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for chunk in iter(lambda: f.read(1024*1024), b''):
            h.update(chunk)
    return h.hexdigest()



def audit_result(base):
    """A zero process exit cannot conceal a skipped required VEM check."""
    result = json.loads((base/'replay-result.json').read_text(encoding='utf-8'))
    if set(result.get('baseline_tests_passed', [])) != set(TESTS):
        raise RuntimeError('baseline test set is incomplete')
    for name in ('configure', 'build', 'baseline-tests', 'selftest_p6_01', 'selftest_p6_02'):
        steps = [step for step in result['steps'] if step['name'] == name]
        if len(steps) != 1 or steps[0]['exit_code'] != 0:
            raise RuntimeError('required replay step failed or missing: ' + name)
        step = steps[0]
        log = base/step['log']
        log.resolve(strict=True).relative_to(base)
        if digest(log) != step['log_sha256']:
            raise RuntimeError('replay log digest mismatch: ' + name)
        if name.startswith('selftest_') and any(
            line.lstrip().startswith('SKIP ') for line in log.read_text(encoding='utf-8', errors='replace').splitlines()
        ):
            raise RuntimeError('required VEM real-artifact check skipped: ' + name)
    if result.get('known_skips'):
        raise RuntimeError('required checks contain disclosed skips')
    print('required replay steps contain no skipped VEM checks', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--snapshot', required=True)
    parser.add_argument('--configure-record')
    parser.add_argument('--audit-only', action='store_true')
    args = parser.parse_args()
    base = Path(args.snapshot).resolve(strict=True)
    if args.audit_only:
        audit_result(base)
        return
    if not args.configure_record:
        parser.error('--configure-record is required for a rebuild')
    source = base / 'source'
    build = base / 'build'
    build.mkdir(exist_ok=False)  # never reuse earlier build products
    result = {'schema_version': 'sigflow.source-replay.v1', 'steps': [],
              'source_manifest_sha256': digest(base / 'manifest.json'),
              'configuration_differences': ['SIGFLOW_EMBED_LOCAL_MODEL=OFF: no private credential copied',
                  'source/build and wx source/root relocated to snapshot'],
              'limitations': ['same-host toolchain and Yosys source remain external prerequisites',
                  'baseline eight tests only; no G1 signature or independent review',
                  'PATH selection does not prove every DLL actually loaded']}
    def save():
        (base / 'replay-result.json').write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    def run(name, argv, env=None):
        print(name, 'running', flush=True)
        p = subprocess.run([str(x) for x in argv], cwd=source, env=env,
                           capture_output=True, timeout=1800)
        log = base / (name + '.log')
        log.write_bytes(p.stdout + b'\n[stderr]\n' + p.stderr)
        result['steps'].append({'name': name, 'argv': [str(x) for x in argv],
                                'cwd': str(source), 'exit_code': p.returncode,
                                'log': log.name, 'log_sha256': digest(log)})
        save()
        print(name, 'exit', p.returncode, flush=True)
        if p.returncode:
            raise RuntimeError(name + ' failed; see ' + str(log))
        return p.stdout
    save()
    verify(base)
    record = json.loads(Path(args.configure_record).read_text(encoding='utf-8-sig'))
    options = list(record['argv'])
    options[options.index('-S')+1] = str(source)
    options[options.index('-B')+1] = str(build)
    for i, option in enumerate(options):
        for key, value in [('SIGFLOW_WX_SRC', source/'3rd/wxWidgets-src'),
                           ('SIGFLOW_WX_ROOT', source/'3rd/wxWidgets-3.2.9'),
                           ('SIGFLOW_EMBED_LOCAL_MODEL', 'OFF')]:
            if option.startswith('-D'+key+'='):
                options[i] = '-D'+key+'='+str(value)
    run('configure', [record['exe'], *options])
    run('build', [record['exe'], '--build', build, '--target', *TARGETS, '--parallel', '8'])
    ctest = Path(record['exe']).with_name('ctest.exe' if os.name=='nt' else 'ctest')
    shown = run('test-inventory', [ctest, '--test-dir', build, '--show-only=json-v1', '-R', REGEX])
    (base / 'test-inventory.json').write_bytes(shown)
    actual = [t['name'] for t in json.loads(shown)['tests']]
    if len(actual) != len(TESTS) or set(actual) != set(TESTS):
        raise RuntimeError('baseline test set mismatch: ' + repr(actual))
    env = os.environ.copy()
    runtime = base / 'runtime'
    runtime.mkdir()
    for key in ('TEMP', 'TMP', 'LOCALAPPDATA'):
        env[key] = str(runtime)
    compiler_root = next(o.split('=',1)[1] for o in options if o.startswith(('-DSIGFLOW_MINGW_ROOT=', '-DMINGW_ROOT=')))
    # No previous build tree in PATH. Preserve only explicit tools and OS directories.
    system = Path(os.environ.get('SystemRoot', '/'))
    path = [build, build/'tests/agent', build/'wxWidgets/lib', Path(compiler_root)/'bin',
            Path(record['exe']).parent, Path(sys.executable).parent]
    if os.name == 'nt':
        path += [system/'System32', system, system/'System32/WindowsPowerShell/v1.0']
    else:
        path += [Path('/usr/bin'), Path('/bin')]
    env['PATH'] = os.pathsep.join(str(p) for p in path)
    env['PYTHONDONTWRITEBYTECODE'] = '1'
    result['test_environment'] = {k:env[k] for k in ('PATH','TEMP','TMP','LOCALAPPDATA')}
    save()
    run('baseline-tests', [ctest, '--test-dir', build, '-R', REGEX, '--output-on-failure',
                          '--output-junit', base/'baseline-junit.xml'], env)
    for name in ('selftest_p6_01', 'selftest_p6_02'):
        run(name, [sys.executable, source/'tests/verification/vem'/(name+'.py')], env)
    # Collect observations without calling them pre-build input proof.
    run('compiler-dependencies', [sys.executable,
         source/'tests/humanize/n1_acceptance/capture_compiler_deps.py', '--build', build,
         '--output', base/'compiler-inputs.json'])
    verify(base)
    result['recorded_source_bytes_unchanged'] = True
    result['baseline_tests_passed'] = actual
    save()
    print('source replay baseline:', len(actual), 'tests passed', flush=True)
    audit_result(base)


if __name__ == '__main__':
    main()
