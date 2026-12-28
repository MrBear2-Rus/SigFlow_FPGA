"""Assemble a new relocatable Debug SDK from a completed wx CMake build."""
from pathlib import Path
import hashlib
import json
import shutil
import sys

def stage(source, build, destination):
    source, build, destination = map(lambda p: Path(p).resolve(), (source, build, destination))
    if destination.exists(): raise ValueError('SDK destination already exists; choose a new prefix')
    libraries = build / 'lib/gcc_x64_dll'
    if not (libraries/'mswud/wx/setup.h').is_file(): raise ValueError('Debug setup.h missing')
    dlls = sorted(libraries.glob('*.dll'))
    if len(dlls) < 14: raise ValueError('Incomplete SDK: build all required wx components first')
    shutil.copytree(source/'include', destination/'include')
    (destination/'debug/lib').mkdir(parents=True)
    (destination/'debug/bin').mkdir()
    shutil.copytree(libraries/'mswud', destination/'debug/lib/mswud')
    for pattern, sub in [('*.a','debug/lib'),('*.dll','debug/bin')]:
        for path in libraries.glob(pattern): shutil.copy2(path, destination/sub/path.name)
    (destination/'licenses').mkdir()
    for name in ['licence.txt','lgpl.txt','licendoc.txt']:
        if (source/'docs'/name).exists(): shutil.copy2(source/'docs'/name,destination/'licenses'/name)
    files=[]
    for path in sorted((destination/'debug/bin').glob('*.dll')):
        with path.open('rb') as stream: digest=hashlib.file_digest(stream,'sha256').hexdigest()
        files.append({'path':path.relative_to(destination).as_posix(),'sha256':digest})
    (destination/'manifest.json').write_text(json.dumps({'version':'3.3.1','configuration':'Debug','image_libraries':'builtin','files':files},indent=2)+'\n',encoding='utf-8')

if __name__ == '__main__':
    if len(sys.argv) != 4: raise SystemExit('usage: stage_wx_sdk.py SOURCE BUILD NEW_DESTINATION')
    stage(*sys.argv[1:])
