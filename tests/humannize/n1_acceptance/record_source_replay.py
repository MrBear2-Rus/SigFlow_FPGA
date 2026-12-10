"""Record post-replay artifacts and reject accidental reads of the original application source."""
import argparse
import hashlib
import json
import re
from pathlib import Path


def sha(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda:f.read(1024*1024), b''):
            h.update(chunk)
    return h.hexdigest()


def record(base):
    base=Path(base).resolve(strict=True)
    source=base/'source'
    source_manifest=json.loads((base/'manifest.json').read_text(encoding='utf-8'))
    original=Path(source_manifest['original_root'])
    sealed={entry['path']:entry['sha256'] for entry in source_manifest['files']}
    actual={p.relative_to(source).as_posix() for p in source.rglob('*') if p.is_file()}
    if actual!=set(sealed):raise RuntimeError('source snapshot inventory changed')
    result=json.loads((base/'replay-result.json').read_text(encoding='utf-8'))
    if not result.get('recorded_source_bytes_unchanged') or len(result.get('baseline_tests_passed',[]))!=8:
        raise ValueError('source replay has not completed all eight baseline tests')
    deps=json.loads((base/'compiler-inputs.json').read_text(encoding='utf-8'))
    unexpected=[]
    groups={'snapshot_source':0,'new_build_generated':0,'original_vendor':0,'external_toolchain':0}
    for entry in deps['inputs']:
        path=source/entry['path'] if entry['location']=='workspace' else Path(entry['path'])
        path=path.resolve(strict=True)
        if sha(path)!=entry['sha256']:
            raise RuntimeError('observed compiler input changed: '+str(path))
        if path.is_relative_to(source):
            if sealed.get(path.relative_to(source).as_posix())!=entry['sha256']:
                raise RuntimeError('compiler consumed unsealed source content: '+str(path))
            groups['snapshot_source']+=1
        elif path.is_relative_to(base/'build'):groups['new_build_generated']+=1
        elif path.is_relative_to(original):
            relative=path.relative_to(original)
            if relative.parts[0] in ('external','3rd'):groups['original_vendor']+=1
            else:unexpected.append(str(path))
        else:groups['external_toolchain']+=1
    inventory=json.loads((base/'test-inventory.json').read_text(encoding='utf-8'))
    outputs={Path(t['command'][0]).resolve(strict=True) for t in inventory['tests']}
    for directory in (base/'build',base/'build/tests/agent',base/'build/wxWidgets/lib'):
        outputs.update(p.resolve() for p in directory.glob('*.dll'))
    artifacts=[]
    for path in sorted(outputs,key=str):
        relative=path.relative_to(base)
        artifacts.append({'path':relative.as_posix(),'sha256':sha(path),'bytes':path.stat().st_size})
    cache=(base/'build/CMakeCache.txt').read_text(encoding='utf-8')
    tools=[]
    for name in ('CMAKE_C_COMPILER','CMAKE_CXX_COMPILER','CMAKE_MAKE_PROGRAM','CMAKE_RC_COMPILER'):
        match=re.search(r'^'+name+r':[^=]+=(.+)$',cache,re.M)
        if not match:raise ValueError('missing tool identity: '+name)
        path=Path(match.group(1).strip()).resolve(strict=True)
        tools.append({'name':name,'path':str(path),'sha256':sha(path)})
    document={'schema_version':'sigflow.source-replay-post-observation.v1',
        'replay_result_sha256':sha(base/'replay-result.json'),
        'source_manifest_sha256':sha(base/'manifest.json'),
        'compiler_inputs_sha256':sha(base/'compiler-inputs.json'),
        'input_groups':groups,'unexpected_original_application_inputs':unexpected,
        'artifacts':artifacts,'tools':tools,
        'limitations':['compiler inputs and tool identities are post-build observations, not immutable external inputs',
            'the source copy has no separate Git metadata; compiler-inputs head_at_observation may identify the enclosing repository, not the source snapshot',
            'DLL artifact hashes identify candidate files on the configured search path, not actual Windows loader events',
            'linker scripts, OS libraries and the full external toolchain are not sealed by this record']}
    (base/'post-observation.json').write_text(json.dumps(document,indent=2)+'\n',encoding='utf-8')
    print('observed inputs:',groups,'artifacts:',len(artifacts),'unexpected app inputs:',len(unexpected))
    if unexpected:raise RuntimeError('original application source was consumed outside the source copy')
    return document


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--snapshot',required=True)
    args=parser.parse_args()
    record(args.snapshot)
