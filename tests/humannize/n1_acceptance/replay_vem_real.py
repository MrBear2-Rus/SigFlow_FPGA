"""Rebuild all full_adder scenarios and require VEM to consume their fresh artifacts.

The verification project is ignored by Git, so copy its actual input bytes explicitly.
No earlier object directory, cache entry or executable is used.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
SKIP_DIRS = {'.git', '.artifacts', '__pycache__', '.cache'}
INPUT_TREES = ['tests/verification/project', 'tests/verification/vem', 'examples/full_adder']


def sha(path):
    h=hashlib.sha256()
    with Path(path).open('rb') as f:
        for chunk in iter(lambda:f.read(1024*1024), b''):h.update(chunk)
    return h.hexdigest()


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--output', required=True)
    parser.add_argument('--verilator-root', required=True)
    parser.add_argument('--uvm-src', required=True)
    parser.add_argument('--compiler-bin', required=True)
    parser.add_argument('--object-root', required=True)
    parser.add_argument('--cxx-flags', default='-O1 -Wa,-mbig-obj')
    parser.add_argument('--unix-bin', default='D:/Program_Files/Git/usr/bin')
    args=parser.parse_args()
    base=Path(args.output).resolve();base.mkdir(parents=True,exist_ok=False)
    source=base/'source';source.mkdir()
    (base/'driver.py').write_bytes(Path(__file__).read_bytes())
    objects=Path(args.object_root).resolve();objects.mkdir(parents=True,exist_ok=False)
    inputs=[]
    for tree in INPUT_TREES:
        for directory,dirs,files in os.walk(ROOT/tree):
            dirs[:]=sorted(d for d in dirs if d not in SKIP_DIRS)
            for name in sorted(files):
                original=Path(directory)/name
                original.resolve(strict=True).relative_to(ROOT)
                relative=original.relative_to(ROOT)
                target=source/relative;target.parent.mkdir(parents=True,exist_ok=True)
                expected=sha(original);target.write_bytes(original.read_bytes())
                if sha(target)!=expected or sha(original)!=expected:
                    raise RuntimeError('input changed while copied: '+str(relative))
                inputs.append({'path':relative.as_posix(),'sha256':expected,'bytes':target.stat().st_size})
    source_identity={'head':subprocess.run(['git','-C',str(ROOT),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip(),
        'input_trees':INPUT_TREES,'excluded_generated_directories':sorted(SKIP_DIRS),'files':inputs}
    (base/'source-manifest.json').write_text(json.dumps(source_identity,indent=2)+'\n',encoding='utf-8')
    env=os.environ.copy()
    compiler=Path(args.compiler_bin).resolve(strict=True)
    vroot=Path(args.verilator_root).resolve(strict=True)
    uvm=Path(args.uvm_src).resolve(strict=True)
    system=Path(os.environ['SystemRoot'])
    unix_bin=Path(args.unix_bin).resolve(strict=True)
    for utility in ['sh.exe','cat.exe','xargs.exe']:
        if not (unix_bin/utility).is_file():raise FileNotFoundError(unix_bin/utility)
    paths=[compiler,unix_bin,Path(sys.executable).parent,system/'System32',system,
           system/'System32/WindowsPowerShell/v1.0',Path('D:/Program_Files/Git/cmd')]
    runtime=base/'runtime';runtime.mkdir()
    env.update(PATH=os.pathsep.join(map(str,paths)),SIGFLOW_VERILATOR_BIN=str(vroot/'bin/verilator_bin.exe'),
        SIGFLOW_VERILATOR_ROOT=str(vroot),SIGFLOW_UVM_SRC=str(uvm),
        CXX=str(compiler/'g++.exe'),CXXFLAGS='-std=c++20 -fcoroutines -Wa,-mbig-obj',
        MAKE=str(compiler/'make.exe'),PYTHONDONTWRITEBYTECODE='1',
        TEMP=str(runtime),TMP=str(runtime),LOCALAPPDATA=str(runtime),
        SIGFLOW_VEM_ARTIFACT_DIR=str(base/'artifacts'),SIGFLOW_VEM_REQUIRE_REAL='1')
    env['SHELL']=(unix_bin/'sh.exe').as_posix()
    env['MAKEFLAGS']=(env.get('MAKEFLAGS','')+' SHELL='+env['SHELL']).strip()
    sys.path.insert(0,str(source/'tests/verification/project'))
    from backend.toolchain import Toolchain
    chain=Toolchain.discover(env)
    tool_before={'identity':chain.as_dict(),'cxx_sha256':sha(compiler/'g++.exe'),
        'make_sha256':sha(compiler/'make.exe'),
        'unix_utilities':{name:sha(unix_bin/name) for name in ['sh.exe','cat.exe','xargs.exe']},
        'verilator_include_sha256':Toolchain._tree_digest(vroot/'include')}
    report={'schema_version':'sigflow.vem-real-replay.v1','started_utc':datetime.now(timezone.utc).isoformat(),
        'source_manifest_sha256':sha(base/'source-manifest.json'),'driver_sha256':sha(base/'driver.py'),'tools_before':tool_before,
        'environment':{k:env[k] for k in ['PATH','CXX','CXXFLAGS','MAKE','MAKEFLAGS','SHELL','TEMP','TMP','LOCALAPPDATA',
            'SIGFLOW_VERILATOR_BIN','SIGFLOW_VERILATOR_ROOT','SIGFLOW_UVM_SRC',
            'PYTHONDONTWRITEBYTECODE','SIGFLOW_VEM_ARTIFACT_DIR','SIGFLOW_VEM_REQUIRE_REAL']},
        'steps':[],'status':'RUNNING',
        'limitations':['same-host external compiler, Verilator and UVM prerequisites',
            'before/after observations do not rule out changes reverted during execution',
            'not an independent review or G1 signature']}
    def save():
        (base/'replay.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    def run(name,argv):
        step={'name':name,'argv':list(map(str,argv)),'cwd':str(source),'status':'RUNNING'}
        report['steps'].append(step);save();print(name,'running',flush=True)
        path=base/(name+'.log')
        with path.open('w',encoding='utf-8') as log:
            p=subprocess.run(step['argv'],cwd=source,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=10800)
        step.update(status='FINISHED',exit_code=p.returncode,log=path.name,log_sha256=sha(path));save()
        print(name,'exit',p.returncode,flush=True)
        if p.returncode:raise RuntimeError(name+' failed; evidence preserved at '+str(path))
    save()
    try:
        run('full-adder', [sys.executable,source/'tests/verification/project/runner/run_project.py',
            '--project','full_adder','--seed','7','--artifact-dir',base/'artifacts',
            '--object-root',objects,'--cache-dir',base/'cache','--no-cache',
            '--cxx-flags='+args.cxx_flags,'--build-timeout','1800'])
        attempts=list((base/'artifacts/full_adder').glob('*/result.json'))
        if len(attempts)!=1:raise RuntimeError('expected exactly one fresh attempt')
        result=json.loads(attempts[0].read_text(encoding='utf-8'))
        project=json.loads((source/'tests/verification/project/projects/full_adder.verification.json').read_text(encoding='utf-8'))
        expected={t['id'] for t in project['tests']};cases=result['scenarios']
        if len(cases)!=len(expected) or {t['id'] for t in cases}!=expected:
            raise RuntimeError('scenario inventory mismatch')
        for case in cases:
            if case['status']!='PASS' or not case['process_exit_ok'] or case['timed_out']:
                raise RuntimeError('scenario did not pass its expectation: '+case['id'])
            if case['expect']=='verification_fail' and not case['verification_failed']:
                raise RuntimeError('expected defect was not detected: '+case['id'])
        report['scenario_ids']=sorted(expected)
        for name in ('selftest_p6_01','selftest_p6_02'):
            run(name,[sys.executable,source/'tests/verification/vem'/(name+'.py')])
            text=(base/(name+'.log')).read_text(encoding='utf-8')
            if any(line.lstrip().startswith('SKIP ') for line in text.splitlines()):
                raise RuntimeError('required VEM check skipped: '+name)
        expected_files={x['path'] for x in inputs}
        actual_files={p.relative_to(source).as_posix() for p in source.rglob('*') if p.is_file()}
        if expected_files!=actual_files:raise RuntimeError('sealed source file set changed')
        for item in inputs:
            if sha(source/item['path'])!=item['sha256']:raise RuntimeError('sealed source changed: '+item['path'])
        for name,digest in tool_before['unix_utilities'].items():
            if sha(unix_bin/name)!=digest:raise RuntimeError('Unix build utility changed')
        after=Toolchain.discover(env)
        if after.fingerprint()!=chain.fingerprint() or sha(compiler/'g++.exe')!=tool_before['cxx_sha256'] or \
           sha(compiler/'make.exe')!=tool_before['make_sha256'] or \
           Toolchain._tree_digest(vroot/'include')!=tool_before['verilator_include_sha256']:
            raise RuntimeError('external tool identities changed')
        report.update(status='PASS',source_bytes_unchanged=True,tools_match=True,
                      attempt_result=str(attempts[0].relative_to(base)),attempt_result_sha256=sha(attempts[0]))
    except BaseException as exc:
        report.update(status='INCOMPLETE',error=str(exc));raise
    finally:
        report['finished_utc']=datetime.now(timezone.utc).isoformat();save()
    print('Fresh full_adder + both real-artifact VEM checks passed',flush=True)


if __name__=='__main__':
    main()
