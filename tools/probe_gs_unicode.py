#!/usr/bin/env python3
"""Explicit game acceptance: 4K/6x and UTF-8 GS paths, reusing a bound HD scene.

Parent-run only: launches the native game on the existing private non-input
Win32 desktop. Requires agent-storage; the selected DDS fixture is disposable.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def injected(text):
    return sorted(set(re.findall(r'\[hd-texture\] injected ([0-9a-f-]+)', text)))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('runner', 'elf', 'disc', 'gs-bundle', 'index', 'reference'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    if not all(os.environ.get(k) for k in ('AGENT_OUT_DIR', 'AGENT_OBJ_DIR')):
        p.error('use agent-storage; this is an explicit private game acceptance run')
    with zipfile.ZipFile(a.reference) as z:
        if z.testzip() is not None:
            p.error('reference archive CRC failure')
        reference = json.loads(z.read('probe-receipt.json'))
        expected = injected(z.read('native.log').decode('utf-8', errors='replace'))
    if not expected or reference['probe_exit_code'] != 0:
        p.error('reference must be an executed HD scene with observed injected keys')
    index = json.loads(a.index.read_text(encoding='utf-8'))
    rows = [e for e in index['entries'] if e['key']['lookup_name'] in expected]
    if sorted(e['key']['lookup_name'] for e in rows) != expected:
        p.error('reference keys must match exactly one original indexed DDS each')
    pack = Path(os.environ['AGENT_OBJ_DIR']) / 'Пак с пробелом_日本' / 'SLUS-21445' / 'replacements'
    pack.mkdir(parents=True)
    copied = []
    for e in rows:
        relative = Path(e['path'])
        if relative.is_absolute() or '..' in relative.parts:
            p.error('unsafe indexed member')
        source = Path(index['pack_root']) / relative
        if source.stat().st_size != e['size'] or sha(source) != e['sha256']:
            p.error('original selected DDS drift: ' + e['path'])
        target = pack / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        if sha(target) != e['sha256']:
            p.error('fixture copy drift')
        copied.append({'path': e['path'], 'sha256': e['sha256'], 'bytes': e['size']})
    outer = Path(os.environ['AGENT_OUT_DIR'])
    out = outer / 'Проверка_日本'
    out.mkdir()
    environment = os.environ.copy()
    environment['AGENT_OUT_DIR'] = str(out)
    command = [sys.executable, str(Path(__file__).with_name('probe_native.py')),
               '--runner', str(a.runner), '--elf', str(a.elf), '--disc', str(a.disc),
               '--gs-bundle', str(a.gs_bundle), '--textures', str(pack),
               '--resolution', '3840x2160', '--scale', '6',
               '--frames', str(reference['observed_frames']), '--timeout', '240']
    for i, value in enumerate(reference['command']):
        if value == '--press':
            command += ['--press', reference['command'][i + 1]]
    result = subprocess.run(command, env=environment, check=False)
    report = {'scope': 'actual native game on private Win32 desktop; not Proton/Deck hardware',
              'original_index': str(a.index), 'reference_archive': str(a.reference),
              'copied_dds': copied, 'copied_bytes': sum(e['bytes'] for e in copied),
              'original_pack_untouched': True, 'native_probe_exit': result.returncode,
              'requested_client': [3840, 2160], 'internal_scale': 6}
    archive = out / 'probe-evidence.zip'
    if archive.is_file():
        with zipfile.ZipFile(archive) as z:
            if z.testzip() is not None:
                raise RuntimeError('new evidence archive CRC failure')
            receipt = json.loads(z.read('probe-receipt.json'))
            observed = injected(z.read('native.log').decode('utf-8', errors='replace'))
        report.update({'observed_frames': receipt['observed_frames'], 'captures': receipt['captures'],
                       'expected_unique_keys': len(expected), 'observed_unique_keys': len(observed),
                       'exact_keys_match': observed == expected,
                       'window_summary': receipt.get('external_gs', {}).get('summary_lines', [])[:2]})
    report['passed'] = result.returncode == 0 and report.get('exact_keys_match', False)
    (outer / 'unicode-4k-receipt.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in report.items() if k not in ('copied_dds', 'window_summary')}, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
