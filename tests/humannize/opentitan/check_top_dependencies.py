"""Compare Verilator's generated dependency set and content with the recorded local profile."""
import hashlib
import json
import sys
from pathlib import Path

repo = Path(__file__).resolve().parents[3]
manifest = json.loads((Path(__file__).parent / 'uart_top_dependencies.json').read_text(encoding='utf-8'))
dep = Path(sys.argv[1]).read_text(encoding='utf-8')
parts = dep.split('  : ', 1)
if len(parts) != 2:
    raise SystemExit('unsupported dependency format')
actual = {}
for entry in parts[1].split():
    path = Path(entry.replace('\\', '/')).resolve(strict=True)
    try:
        relative = path.relative_to(repo).as_posix()
    except ValueError as exc:
        raise SystemExit('dependency outside workspace: ' + str(path)) from exc
    actual[relative] = hashlib.sha256(path.read_bytes()).hexdigest()
expected = {item['path']: item['sha256'] for item in manifest['inputs']}
if actual != expected:
    missing = sorted(expected.keys() - actual.keys())
    added = sorted(actual.keys() - expected.keys())
    changed = sorted(k for k in actual.keys() & expected.keys() if actual[k] != expected[k])
    raise SystemExit(f'dependency mismatch: missing={missing}, added={added}, changed={changed}')
print(f'{len(actual)} dependencies match')
