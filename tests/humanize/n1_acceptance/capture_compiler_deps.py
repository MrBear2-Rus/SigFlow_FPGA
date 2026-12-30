"""Capture post-build compiler dependency hashes; not a pre-build or immutable snapshot."""
import argparse
import hashlib
import json
import subprocess
from datetime import datetime, timezone
from pathlib import Path


def digest(path):
    before = path.stat()
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(chunk)
    after = path.stat()
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise RuntimeError(f'changed while hashing: {path}')
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    build = Path(args.build).resolve(strict=True)
    repo = Path(__file__).resolve().parents[3]
    depfiles = sorted(build.rglob('*.obj.d'))
    if not depfiles:
        raise RuntimeError('no compiler dependency files')
    paths = set()
    for dep in depfiles:
        lines = dep.read_text(encoding='utf-8', errors='strict').splitlines()
        if not lines or not lines[0].endswith(': \\'):
            raise RuntimeError(f'unsupported dependency format: {dep}')
        for line in lines[1:]:
            entry = line.strip()
            if entry.endswith('\\'):
                entry = entry[:-1].rstrip()
            if not entry:
                continue
            path = Path(entry.replace('\\ ', ' ')).resolve(strict=True)
            if not path.is_file():
                raise RuntimeError(f'not a dependency file: {path}')
            paths.add(path)
    files = []
    for path in sorted(paths, key=str):
        try:
            name = path.relative_to(repo).as_posix()
            location = 'workspace'
        except ValueError:
            name = str(path)
            location = 'external'
        files.append({'path': name, 'location': location, 'sha256': digest(path)})
    head = subprocess.run(['git', '-C', str(repo), 'rev-parse', 'HEAD'], capture_output=True, text=True, check=True).stdout.strip()
    document = {'schema_version':'sigflow.compiler-deps.v0', 'observed_utc':datetime.now(timezone.utc).isoformat(),
        'head_at_observation':head, 'build_directory':str(build), 'dependency_file_count':len(depfiles),
        'compiler_dependency_files':[{'path':str(p.relative_to(build)), 'sha256':digest(p)} for p in depfiles],
        'inputs':files, 'limitations':['post-build observation, not proof of inputs at build time',
        'only dependencies recorded by existing compiler .obj.d files', 'metadata checks do not rule out concurrent change and restoration']}
    Path(args.output).write_text(json.dumps(document, indent=2)+'\n', encoding='utf-8')
    print(f'{len(depfiles)} dependency files; {len(files)} unique inputs')

if __name__ == '__main__':
    main()
