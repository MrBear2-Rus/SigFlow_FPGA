"""Capture current tracked bytes, declared untracked source roots and vendored 3rd inputs.

This is a source copy, not a complete machine/container image or an atomic FS snapshot.
External toolchains/runtime dependencies still require separately recorded identities.
"""
import argparse
import hashlib
import json
import subprocess
from datetime import datetime, timezone
from pathlib import Path

SOURCE_ROOTS = {'main', 'core', 'include', 'cmake', 'InnerPlugin', 'tests', 'agent',
                'contracts', 'registry', 'external', 'assets', 'resources', 'examples',
                'rtl', 'tools', 'sigflowAgent'}
SOURCE_PREFIXES = ('Lab_Bear2/RTL_Viewer_Bear2/', 'Lab_Bear2/Verilog_Project_Atlas/')


def git(repo, *args):
    return subprocess.run(['git', '-C', str(repo), *args], capture_output=True, check=True).stdout


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def names(data):
    return [p.decode('utf-8') for p in data.split(b'\0') if p]


def capture(repo, output):
    repo = Path(repo).resolve(strict=True)
    output = Path(output).resolve()
    if output == repo or repo.is_relative_to(output):
        raise ValueError('snapshot must not contain the input repository')
    if output.exists():
        raise FileExistsError(output)
    paths = {name: 'tracked-current-bytes' for name in names(git(repo, 'ls-files', '-z'))}
    untracked = names(git(repo, 'ls-files', '--others', '--exclude-standard', '-z'))
    omitted = []
    for name in untracked:
        if Path(name).parts[0] in SOURCE_ROOTS or name.startswith(SOURCE_PREFIXES):
            paths[name] = 'declared-untracked-source'
        else:
            omitted.append(name)
    vendor = repo / '3rd'
    if vendor.is_dir():
        for p in vendor.rglob('*'):
            if p.is_file() and '.git' not in p.relative_to(vendor).parts:
                paths[p.relative_to(repo).as_posix()] = 'vendored-3rd-input'
    # Select paths before creating output; a destination in the source set is an error.
    for name in paths:
        candidate = repo / name
        if candidate == output or output in candidate.parents:
            raise ValueError('snapshot output overlaps selected source paths')
    head = git(repo, 'rev-parse', 'HEAD').decode().strip()
    dirty = git(repo, 'status', '--porcelain=v1', '-z', '--untracked-files=all')
    diff = git(repo, 'diff', 'HEAD', '--binary')
    output.mkdir(parents=True, exist_ok=False)
    source = output / 'source'
    source.mkdir()
    entries, deleted = [], []
    for name, origin in sorted(paths.items()):
        path = repo / name
        if not path.exists() and not path.is_symlink():
            if origin == 'tracked-current-bytes':
                deleted.append(name)
                continue
            raise FileNotFoundError(path)
        resolved = path.resolve(strict=True)
        resolved.relative_to(repo)  # never copy an out-of-repository symlink target
        if not resolved.is_file():
            raise ValueError('unsupported non-file source: ' + name)
        target = source / name
        target.parent.mkdir(parents=True, exist_ok=True)
        before = path.stat()
        h = hashlib.sha256()
        with path.open('rb') as src, target.open('xb') as dst:
            for chunk in iter(lambda: src.read(1024 * 1024), b''):
                dst.write(chunk)
                h.update(chunk)
        after = path.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise RuntimeError('source changed while copying: ' + name)
        expected = h.hexdigest()
        if sha(target) != expected:
            raise RuntimeError('snapshot copy differs: ' + name)
        entries.append({'path': name, 'origin': origin, 'bytes': after.st_size,
                        'sha256': expected})
    # A second sweep detects ordinary edits during the copy, including file-set changes.
    for entry in entries:
        if sha(repo / entry['path']) != entry['sha256']:
            raise RuntimeError('source changed during snapshot: ' + entry['path'])
    if git(repo, 'rev-parse', 'HEAD').decode().strip() != head or \
       git(repo, 'status', '--porcelain=v1', '-z', '--untracked-files=all') != dirty:
        raise RuntimeError('repository HEAD or dirty path set changed during snapshot')
    (output / 'tracked.diff').write_bytes(diff)
    (output / 'git-status.z').write_bytes(dirty)
    manifest = {'schema_version': 'sigflow.source-snapshot.v1', 'head': head,
        'captured_utc': datetime.now(timezone.utc).isoformat(), 'original_root': str(repo),
        'source_directory': 'source', 'files': entries, 'deleted_tracked': deleted,
        'omitted_untracked_paths': omitted,
        'tracked_diff_sha256': hashlib.sha256(diff).hexdigest(),
        'limitations': ['unrelated untracked roots are listed but not copied',
            'ignored inputs outside 3rd are not included (external tool/runtime paths stay separate)',
            'copy and post-check are not an atomic snapshot; reverted concurrent changes may escape detection',
            'a rebuild and test run from this source copy must be recorded separately']}
    (output / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print(f"snapshot: {len(entries)} files, {sum(x['bytes'] for x in entries)} bytes, {len(deleted)} deleted tracked paths")
    return manifest


def verify(output):
    output = Path(output).resolve(strict=True)
    manifest = json.loads((output / 'manifest.json').read_text(encoding='utf-8'))
    source = output / 'source'
    expected = {entry['path'] for entry in manifest['files']}
    actual = {p.relative_to(source).as_posix() for p in source.rglob('*') if p.is_file()}
    if actual != expected:
        raise RuntimeError('snapshot file set mismatch: added=' + repr(sorted(actual-expected)) +
                           ' missing=' + repr(sorted(expected-actual)))
    for entry in manifest['files']:
        p = source / entry['path']
        p.resolve(strict=True).relative_to(source)
        if sha(p) != entry['sha256']:
            raise RuntimeError('snapshot digest mismatch: ' + entry['path'])
    for name in manifest['deleted_tracked']:
        if (source / name).exists():
            raise RuntimeError('deleted tracked path restored: ' + name)
    if sha(output / 'tracked.diff') != manifest['tracked_diff_sha256']:
        raise RuntimeError('tracked diff digest mismatch')
    print('snapshot verified:', len(manifest['files']), 'files')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--repo', default=str(Path(__file__).resolve().parents[3]))
    parser.add_argument('--output', required=True)
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    if args.verify:
        verify(args.output)
    else:
        capture(args.repo, args.output)


if __name__ == '__main__':
    main()
