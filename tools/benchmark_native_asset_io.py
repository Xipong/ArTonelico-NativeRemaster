"""Compare public installed-RPK, mono AFS restart and stereo ADX workloads.

Run with --baseline /path/to/pinned/checkout and optionally --candidate PATH.
The RPK roster comes from the checked-in ELF. All member contents are synthetic.
--pairs alternates execution order; the JSON includes timings and witness hashes.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import statistics
import struct
import subprocess
import tempfile

import install_rpk_assets as rpk


PROJECT = Path(__file__).resolve().parents[1]


def make_rpk(data, boot_source):
    boot = data / 'boot.elf'
    shutil.copyfile(boot_source, boot)
    for _, size, name in rpk._elf_rows(boot.read_bytes()):
        file = data / rpk.PHYSICAL_PATH / name
        file.parent.mkdir(parents=True, exist_ok=True)
        with file.open('wb') as output:
            output.truncate(size)
            if name.startswith('Event/'):
                output.write(hashlib.sha256(name.encode('ascii')).digest()[:size])
    start = boot.stat().st_size
    with (data / 'prefix').open('wb') as output:
        output.truncate(rpk.COMPONENT_OFFSET - start)
    layout = data / 'disc.at1layout'
    layout.write_text(
        f'AT1LAY01\n{rpk.COMPONENT_OFFSET + rpk.ARCHIVE_BYTES}\t{"0"*64}\n'
        f'0\t{start}\t{rpk.ELF_SHA256}\tboot.elf\n'
        f'{start}\t{rpk.COMPONENT_OFFSET-start}\t{"0"*64}\tprefix\n'
        f'{rpk.COMPONENT_OFFSET}\t{rpk.ARCHIVE_BYTES}\t{rpk.ARCHIVE_SHA256}\t{rpk.COMPONENT_PATH}\n',
        encoding='ascii')
    return layout


def make_adx(samples, channels):
    header = 40 if channels == 1 else 96
    blocks = (samples + 31) // 32
    payload = bytearray(header + channels * 18 * blocks)
    struct.pack_into('>HHBBBBIIHBB', payload, 0, 0x8000, header - 4, 3, 18, 4, channels,
                     24000 * channels, samples, 500, 4, 0)
    if channels == 2:
        start, end = 113, samples - 4
        struct.pack_into('>hhhh', payload, 24, 123, -432, 678, -234)
        struct.pack_into('>IIIII', payload, 36, 1, start, header + start // 32 * 36,
                         end, header + (end + 31) // 32 * 36)
    payload[header-6:header] = b'(c)CRI'
    for block in range(blocks):
        for channel in range(channels):
            at = header + (channels * block + channel) * 18
            scale = (block + 700) % 800 if channels == 1 else (block + 300 * channel) % 32000
            struct.pack_into('>H', payload, at, scale)
            payload[at+2:at+18] = bytes((block + 13 * channel + 17 * n) % 256 for n in range(16))
    return payload


def make_sse(directory, samples):
    directory.mkdir()
    adx = make_adx(samples, 1)
    count = 190
    catalog = bytearray(8 + count * 8)
    struct.pack_into('<4sI', catalog, 0, b'AFS\0', count)
    with (directory / 'SSE.AFS').open('wb') as archive:
        offset = 2048
        for i in range(count):
            if i < 64:
                payload = bytearray(adx)
                payload[42] ^= i
            else:
                payload = adx[:40]
            struct.pack_into('<II', catalog, 8 + i * 8, offset, len(payload))
            archive.seek(offset)
            archive.write(payload)
            offset = (offset + len(payload) + 2047) // 2048 * 2048
        archive.seek(0)
        archive.write(catalog)


def build(checkout, output):
    native = checkout / 'native'
    rt = checkout / 'upstream/runtime/runtime'
    iop = rt / 'src/iop'
    common = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-pthread', '-O3', '-DNDEBUG',
              '-I' + str(native), '-I' + str(iop), '-I' + str(rt / 'include'),
              native / 'at1_game_data_layout.cpp', iop / 'native_adx.cpp']
    subprocess.run([*common, PROJECT / 'tests/resources/asset_io_bench.cpp', '-o', output / 'files'], check=True)
    subprocess.run([*common, PROJECT / 'tests/audio/native_mono_archive_cpu.cpp',
                    iop / 'at1_mono_audio.cpp', iop / 'native_lossless_game.cpp', iop / 'native_lossless_music.cpp',
                    '-o', output / 'mono'], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--candidate', type=Path, default=PROJECT)
    parser.add_argument('--pairs', type=int, default=7)
    args = parser.parse_args()
    if args.pairs < 1:
        parser.error('--pairs must be positive')
    timings = {'baseline': [], 'candidate': []}
    hashes = {}
    revisions = {}
    with tempfile.TemporaryDirectory(prefix='at1-assets-') as folder:
        data = Path(folder)
        layout = make_rpk(data, args.baseline / 'game-data/boot.elf')
        make_sse(data / 'SSE', 131072)
        track = data / 'stereo.adx'
        track.write_bytes(make_adx(131087, 2))
        for side in timings:
            checkout = getattr(args, side).resolve()
            revisions[side] = subprocess.check_output(['git', '-C', checkout, 'rev-parse', 'HEAD'], text=True).strip()
            (data / side).mkdir()
            build(checkout, data / side)
        for n in range(args.pairs):
            for side in (list(timings) if n % 2 == 0 else reversed(timings)):
                result = {}
                for exe, inputs in [('files', [layout, track]), ('mono', ['--benchmark-replay', data])]:
                    witness = data / (exe + '.bin')
                    text = subprocess.check_output([data / side / exe, *inputs, witness], text=True, timeout=60)
                    for line in text.splitlines():
                        key, value = line.split()
                        result[key] = float(value)
                    digest = hashlib.sha256(witness.read_bytes()).hexdigest()
                    if hashes.setdefault(exe, digest) != digest:
                        raise RuntimeError(f'{side} {exe} returned different output')
                timings[side].append(result)
    median = {side: {k: statistics.median(row[k] for row in rows) for k in rows[0]}
              for side, rows in timings.items()}
    print(json.dumps({'sha': revisions, 'output_sha256': hashes, 'runs_ms': timings, 'median_ms': median},
                     indent=2))


if __name__ == '__main__':
    main()
