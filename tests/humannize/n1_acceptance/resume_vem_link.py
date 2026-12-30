"""Resume this round's freshly compiled UVM objects after a shell-only archive failure."""
import argparse, copy, hashlib, importlib.util, json, os, subprocess, sys, uuid
from datetime import datetime, timezone
from pathlib import Path
sys.dont_write_bytecode=True

def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def write(p,x):p.write_text(json.dumps(x,indent=2)+'\n',encoding='utf-8')

def main():
    parser=argparse.ArgumentParser();parser.add_argument('--attempt',required=True);args=parser.parse_args()
    base=Path(args.attempt).resolve(strict=True);source=base/'source';out=base/'resume';out.mkdir(exist_ok=False)
    prior=json.loads((base/'replay.json').read_text(encoding='utf-8'))
    sealed=json.loads((base/'source-manifest.json').read_text(encoding='utf-8'))
    for item in sealed['files']:
        if sha(source/item['path'])!=item['sha256']:raise RuntimeError('source changed before resume')
    original_path=next((base/'artifacts/full_adder').glob('*/result.json'))
    old=json.loads(original_path.read_text(encoding='utf-8'))
    env=os.environ.copy();env.update(prior['environment'])
    unix=Path('D:/Program_Files/Git/usr/bin');shell=unix/'sh.exe'
    env['PATH']=str(unix)+os.pathsep+env['PATH']
    # Keep the compiler ahead of Unix tools so the same GCC/binutils build is used.
    compiler=Path(env['CXX']).parent;env['PATH']=str(compiler)+os.pathsep+env['PATH']
    env['PYTHONDONTWRITEBYTECODE']='1'
    if sha(Path(env['CXX']))!=prior['tools_before']['cxx_sha256']:raise RuntimeError('compiler changed')
    make=Path(env['MAKE']);attempt=datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%S.%fZ')+'-'+uuid.uuid4().hex[:8]
    case=out/'artifacts/full_adder'/attempt;case.mkdir(parents=True)
    result=copy.deepcopy(old);result.update(attempt_id=attempt,started_at_utc=datetime.now(timezone.utc).isoformat(),
        builds=[],scenarios=[],resumed_from=str(original_path),resumed_from_sha256=sha(original_path),
        cache={'enabled':False,'resume_current_round_objects':True})
    initial_argv=prior['steps'][0]['argv']
    object_root=Path(initial_argv[initial_argv.index('--object-root')+1]).resolve(strict=True)
    records=[];executables={}
    for build in old['builds']:
        i=build['index'];mdir=Path(build['command'][build['command'].index('--Mdir')+1]).resolve(strict=True)
        mdir.relative_to(object_root)
        objects={p.name:sha(p) for p in mdir.glob('*.o')}
        if not objects:raise RuntimeError('no current-round objects')
        command=[str(make),'-C',str(mdir),'-f','Vtb_fa_top.mk','SHELL='+shell.as_posix(),'-j','1']
        log=case/('build_'+str(i)+'.log');print('archive/link',i,'running',flush=True)
        with log.open('w',encoding='utf-8') as f:
            p=subprocess.run(command,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=300)
        record={'index':i,'command':command,'exit_code':p.returncode,'log':str(log),'log_sha256':sha(log),
                'reused_current_round_objects':objects,'source_build_record':build}
        records.append(record);write(out/'link-records.json',records)
        if p.returncode:raise RuntimeError('archive/link failed: '+str(log))
        for name,digest in objects.items():
            if sha(mdir/name)!=digest:raise RuntimeError('object changed unexpectedly during link')
        exe=mdir/'Vtb_fa_top.exe'
        if not exe.is_file():raise RuntimeError('linked executable missing')
        record['executable_sha256']=sha(exe);executables[i]=exe
        result['builds'].append(record)
    sys.path.insert(0,str(source/'tests/verification/project'))
    runner=source/'tests/verification/project/runner/run_project.py'
    spec=importlib.util.spec_from_file_location('sealed_runner',runner);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    project=json.loads((source/'tests/verification/project/projects/full_adder.verification.json').read_text(encoding='utf-8'))
    index={c['id']:c['build_index'] for c in old['scenarios']}
    for test in project['tests']:
        i=index[test['id']];wave=case/('wave_'+test['id']+'.vcd');cwd=case/('cov_'+test['id']);cwd.mkdir()
        config=module.merged_config(project,test)
        plus=[f"+UVM_TESTNAME={test['test']}",'+SF_SEED=7','+SF_WAVE='+module.normalized(wave),*module.config_args(config),*test.get('args',[])]
        code,text,timed=module.run_command([str(executables[i]),*plus],cwd=cwd,env=env,timeout=180)
        log=case/('run_'+test['id']+'.log');log.write_text(text,encoding='utf-8')
        item=module.evaluate_scenario(test,module.parse_run(text),text,code,timed)
        item.update(build_index=i,run_exit_code=code,timed_out=timed,run_args=plus,run_log=str(log),
                    wave=str(wave) if wave.is_file() else None,wave_bytes=wave.stat().st_size if wave.is_file() else 0)
        if not wave.is_file() or not item['process_exit_ok']:item['status']='FAIL';item['reasons'].append('missing wave or bad process exit')
        result['scenarios'].append(item);print(test['id'],item['status'],flush=True)
    result.update(verdict='PASS' if len(result['scenarios'])==11 and all(c['status']=='PASS' for c in result['scenarios']) else 'FAIL',
                  finished_at_utc=datetime.now(timezone.utc).isoformat())
    write(case/'result.json',result)
    write(case/'run_manifest.json',{'schema':'sigflow.run-manifest.v1','case_id':'full_adder','attempt_id':attempt,
          'project_file':result['project_file'],'project_sha256':result['project_sha256'],'seed':7,
          'tool':result['tool'],'builds':result['builds'],'scenarios':result['scenarios'],'verdict':result['verdict']})
    write(out/'link-records.json',records)
    if result['verdict']!='PASS':raise RuntimeError('one or more scenarios failed')
    env.update(SIGFLOW_VEM_ARTIFACT_DIR=str(out/'artifacts'),SIGFLOW_VEM_REQUIRE_REAL='1')
    for name in ['selftest_p6_01','selftest_p6_02']:
        log=out/(name+'.log')
        with log.open('w',encoding='utf-8') as f:
            p=subprocess.run([sys.executable,str(source/'tests/verification/vem'/(name+'.py'))],env=env,stdout=f,stderr=subprocess.STDOUT,timeout=180)
        text=log.read_text(encoding='utf-8');print(name,'exit',p.returncode,flush=True)
        if p.returncode or any(s.lstrip().startswith('SKIP ') for s in text.splitlines()):raise RuntimeError('real VEM check failed or skipped')
    for item in sealed['files']:
        if sha(source/item['path'])!=item['sha256']:raise RuntimeError('sealed source changed')
    write(out/'summary.json',{'status':'PASS','scenario_count':11,'real_vem_checks':2,'skip_count':0,
          'result':str(case/'result.json'),'result_sha256':sha(case/'result.json'),
          'source_manifest_sha256':sha(base/'source-manifest.json'),'source_bytes_unchanged':True,
          'shell':str(shell),'shell_sha256':sha(shell),'resume_scope':'same-round freshly compiled O1 objects; archive/link and all scenarios rerun',
          'limitations':['not independent review or human G1 sign-off']})

if __name__=='__main__':main()
