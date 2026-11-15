#!/usr/bin/env python3
"""Read-only, bounded audio-format metadata probe; never decodes/plays music.

Only tiny AFS headers/name tables and known FP module/bank members are read.
The raw source image is opened rb. No game, device, save or config is opened.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

sys.dont_write_bytecode = True
P = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(P / 'tools'))
import artonelico_resources as ar


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--root', type=Path, required=True)
    ap.add_argument('--report', type=Path, required=True)
    a = ap.parse_args()
    manifest_bytes = (a.root / 'input-manifest.json').read_bytes()
    manifest = json.loads(manifest_bytes)
    elf = (a.root / 'SLPS_256.04').read_bytes()
    assert sha(elf) == manifest['elf']['sha256']
    rpk = a.root / 'RPK.BIN'
    entries = ar.read_elf_index(elf, rpk.stat().st_size)
    segments = ar.elf_segments(elf)
    report = {'scope': 'static local byte metadata; no music decode, runtime, device or listening acceptance',
              'elf_sha256': sha(elf), 'manifest_sha256': sha(manifest_bytes),
              'image_sha256_claim_from_prior_manifest_not_rehashed_here': manifest['source']['sha256'],
              'afs': [], 'modules_and_banks': []}
    image = Path(manifest['source']['path'])
    before = {str(p): [p.stat().st_size, p.stat().st_mtime_ns] for p in (image, rpk)}
    with image.open('rb') as stream:
        for ent in manifest['inventory']:
            if not ent['path'].startswith('SOUND/'):
                continue
            base, size = ent['sector'] * 2048, ent['size']
            stream.seek(base)
            header = stream.read(8)
            assert header[:4] == b'AFS\0'
            count = int.from_bytes(header[4:8], 'little')
            assert 0 < count <= 1000
            table = stream.read(8 * count + 8)
            name_off, name_size = struct.unpack_from('<II', table, 8 * count)
            assert name_size == count * 48 and name_off + name_size <= size
            stream.seek(base + name_off)
            names = stream.read(name_size)
            items = []
            for i in range(count):
                off, length = struct.unpack_from('<II', table, i * 8)
                assert off + length <= size and length >= 40
                stream.seek(base + off)
                h = stream.read(min(length, 256))
                assert h[:2] == b'\x80\0'
                start = int.from_bytes(h[2:4], 'big') + 4
                assert start <= length
                item = {'ordinal': i, 'name': names[i * 48:i * 48 + 32].split(b'\0')[0].decode('ascii'),
                        'header_sha256': sha(h), 'bytes': length, 'encoding': h[4],
                        'block_bytes': h[5], 'bits': h[6], 'channels': h[7],
                        'rate': int.from_bytes(h[8:12], 'big'), 'samples': int.from_bytes(h[12:16], 'big'),
                        'highpass': int.from_bytes(h[16:18], 'big'), 'version': h[18], 'data_start': start}
                assert (item['encoding'], item['block_bytes'], item['bits'], item['version']) == (3, 18, 4, 4)
                if start >= 56 and int.from_bytes(h[36:40], 'big') == 1:
                    ls, lb, le, eb = struct.unpack_from('>4I', h, 40)
                    assert ls < le <= item['samples'] and start <= lb < eb <= length
                    item['loop'] = {'start_sample': ls, 'start_byte': lb, 'end_sample': le, 'end_byte': eb}
                items.append(item)
            formats = Counter((e['encoding'], e['block_bytes'], e['bits'], e['channels'], e['rate'], e['version']) for e in items)
            report['afs'].append({'path': ent['path'], 'sector': ent['sector'], 'bytes': size,
                                  'entries': count, 'loop_headers_validated': sum('loop' in e for e in items),
                                  'formats': [{'encoding_block_bits_channels_rate_version': list(k), 'count': v} for k, v in formats.items()],
                                  'items': items})
    with rpk.open('rb') as stream:
        for pack_name, terms in [
            ('fpack/modules.fp', ['modules/cri_adxi.irx.lzr', 'modules/libsd.irx.lzr', 'modules/modhsyn.irx.lzr',
                                  'modules/modmidi.irx.lzr', 'modules/ezmidi.irx.lzr']),
            ('fpack/bgm_qv_chikaku.fp', ['sound/bgm/qv_chikaku.sq.lzr', 'sound/bgm/qv_chikaku.hd.lzr', 'sound/bgm/qv_chikaku.bd'])]:
            parent = next(e for e in entries if e.name == pack_name)
            for term in terms:
                off = elf.index(term.encode() + b'\0')
                va = next(v + off - o for o, v, size in segments if o <= off < o + size)
                refs = [m.start() for m in re.finditer(re.escape(struct.pack('<I', va)), elf) if m.start() % 4 == 0]
                assert len(refs) == 1
                _, sector, length = struct.unpack_from('<III', elf, refs[0])
                assert sector * 2048 + length <= parent.size and length <= 1024 * 1024
                stream.seek(parent.offset + sector * 2048)
                data = stream.read(length)
                if term.endswith('.lzr'):
                    data = ar.decompress_lzr(data)
                markers = [x.decode('ascii') for x in re.findall(rb'[ -~]{5,}', data)
                           if re.search(rb'ADX Driver Ver|PsIIlibsd|PsIImodhsyn|PsIImodmidi|EzMIDI driver version|Synthesizer_Module|Sequencer_Module', x)]
                report['modules_and_banks'].append({'pack': pack_name, 'member': term, 'elf_triple_file_offset': hex(refs[0]),
                                                    'decoded_bytes': len(data), 'decoded_sha256': sha(data),
                                                    'first_32_bytes_hex': data[:32].hex(), 'version_markers': markers})
    report['sources_unchanged_size_mtime'] = before == {str(p): [p.stat().st_size, p.stat().st_mtime_ns] for p in (image, rpk)}
    assert report['sources_unchanged_size_mtime']
    a.report.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({'status': 'passed', 'report': str(a.report),
                      'afs': [{k: e[k] for k in ('path', 'entries', 'loop_headers_validated', 'formats')} for e in report['afs']],
                      'modules': len(report['modules_and_banks'])}, indent=2))


if __name__ == '__main__':
    main()
