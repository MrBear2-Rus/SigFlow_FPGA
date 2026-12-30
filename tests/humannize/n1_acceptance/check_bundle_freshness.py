"""Check recorded candidate manifest entries against the current workspace.

Historical bundle validity is separate: this reports staleness and never rewrites evidence.
"""
import argparse
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DOMAINS = ('source', 'input', 'contract', 'oracle')

def check(bundle_dir, root=ROOT):
    root = Path(root).resolve(strict=True)
    issues = []
    for domain in DOMAINS:
        manifest = Path(bundle_dir) / (domain + '-manifest.txt')
        for line in manifest.read_text(encoding='utf-8').splitlines():
            digest, separator, name = line.partition('  ')
            if not separator or len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest):
                raise ValueError('malformed manifest entry: ' + domain)
            path = (root / name).resolve()
            try:
                path.relative_to(root)
            except ValueError:
                raise ValueError('manifest path escapes workspace')
            if not path.is_file():
                issues.append({'domain':domain, 'path':name, 'reason':'missing'})
            elif hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                issues.append({'domain':domain, 'path':name, 'reason':'changed'})
    return issues

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--bundles', default=str(ROOT/'tests/humannize/n1_acceptance/bundles'))
    args = parser.parse_args()
    base = Path(args.bundles)
    tasks = sorted(base.glob('N1-T*/bundle.json'))
    if not tasks:
        raise SystemExit('no candidate bundles found')
    result = {p.parent.name: check(p.parent) for p in tasks}
    print(json.dumps(result, ensure_ascii=False, indent=2))
    raise SystemExit(1 if any(result.values()) else 0)

if __name__ == '__main__':
    main()
