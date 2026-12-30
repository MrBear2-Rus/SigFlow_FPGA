"""Rebuild N1 targets in a new directory with bounded pre/post dependency observations."""
import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CAPTURE = ROOT / 'tests/humanize/n1_acceptance/capture_compiler_deps.py'

def run(argv, log):
    print('running:', argv[0], *argv[1:4], flush=True)
    with log.open('w', encoding='utf-8') as output:
        result = subprocess.run(argv, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT)
    print('exit:', result.returncode, 'log:', log, flush=True)
    if result.returncode:
        raise SystemExit(result.returncode)

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--reference-build', required=True)
    parser.add_argument('--configure-record', required=True)
    parser.add_argument('--new-build', required=True)
    args = parser.parse_args()
    new = Path(args.new_build).resolve()
    new.mkdir(parents=False, exist_ok=False)
    config = json.loads(Path(args.configure_record).read_text(encoding='utf-8-sig'))
    config_args = list(config['argv'])
    pos = config_args.index('-B') + 1
    config_args[pos] = str(new)
    (new / 'configure-command.json').write_text(json.dumps([config['exe'], *config_args], indent=2)+'\n',encoding='utf-8')
    capture = [sys.executable, str(CAPTURE), '--build', args.reference_build]
    run(capture + ['--output', str(new / 'inputs-before.json')], new / 'capture-before.log')
    run([config['exe'], *config_args], new / 'configure.log')
    targets = ['rtl_project_tests','rtl_hierarchy_trace_tests','rtl_sim_tests','rtl_seq_sim_tests',
               'rtl_p1_wave_tests','rtl_sim_gateway_smoke','edu_snapshot_grant_smoke','k1_production_tests']
    run([config['exe'], '--build', str(new), '--target', *targets, '--parallel', '8'], new / 'build.log')
    run(capture + ['--output', str(new / 'inputs-after.json')], new / 'capture-after.log')
    before = json.loads((new / 'inputs-before.json').read_text(encoding='utf-8'))
    after = json.loads((new / 'inputs-after.json').read_text(encoding='utf-8'))
    a = {(x['location'], x['path']): x['sha256'] for x in before['inputs']}
    b = {(x['location'], x['path']): x['sha256'] for x in after['inputs']}
    result = {'match': a == b, 'before_count':len(a), 'after_count':len(b),
              'missing':sorted(str(x) for x in a.keys()-b.keys()),
              'added':sorted(str(x) for x in b.keys()-a.keys()),
              'changed':sorted(str(x) for x in a.keys() & b.keys() if a[x] != b[x]),
              'limitations':['reference dependency files reflect earlier builds, not complete fresh build inputs',
                 'before/after hashes cannot detect a change that is reverted during build',
                 'no test execution or independent review performed by this script']}
    (new / 'comparison.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print('known inputs match:', result['match'], flush=True)
    if not result['match']: raise SystemExit(1)

if __name__ == '__main__': main()
