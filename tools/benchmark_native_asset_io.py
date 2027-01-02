"""Compare public installed-RPK, mono AFS restart and stereo ADX workloads.

Run with --baseline /path/to/pinned/checkout and optionally --candidate PATH.
Pass --game-data for the installed retail media. Without it, member contents are synthetic.
--pairs alternates execution order; the JSON includes timings and witness hashes.
"""
import argparse
import hashlib
import json
import os
import resource
from pathlib import Path
import shlex
import statistics
import struct
import subprocess
import tempfile

import install_rpk_assets as rpk
import program_image


PROJECT = Path(__file__).resolve().parents[1]


def make_lzr(size, name):
    """Fill one exact retail catalog extent with reproducible, non-retail LZR tokens."""
    seed = hashlib.sha256(name.encode('ascii')).digest()
    # Each full flag byte describes four tokens, covering literal bytes, literal
    # spans, fills and both overlapping and non-overlapping backreferences.
    # Keep the decoded length alongside each group's encoded operands.
    groups = (
        (0b01000000, bytes([32]) + seed + seed[:3], 35),
        (0b00000000, seed[:4], 4),
        (0b11111111, bytes([1, 15, 1, 31, 0, 63, 0, 31]), 60),
        (0b10101100, bytes([35, seed[3], 27, seed[4], 1, 63, seed[7]]), 78),
        (0b00111111, bytes([seed[0], 1, 9, 0, 127, 1, 95]), 40),
        (0b01101111, bytes([12]) + seed[:12] + bytes([29, seed[0], 1, 14, 0, 79]), 70),
    )
    cycle = [groups[i] for i in (0, 1, 1, 2, 4, 1, 3, 2, 5, 2, 1, 2, 4, 2, 1, 3)]
    flags = bytes(group[0] for group in cycle)
    operands = b''.join(group[1] for group in cycle)
    repeats, extra = divmod(size - 16 - 5, len(flags) + len(operands))
    # One final literal span uses a flag, a length byte and the remainder.
    tail = 3 + extra
    if repeats < 0 or tail > 255:
        raise ValueError(f'Cannot fill LZR catalog extent {size}')
    tokens = repeats * len(flags) * 4 + 1
    body = operands * repeats + bytes([tail]) + (seed * 8)[:tail]
    output_size = repeats * sum(group[2] for group in cycle) + tail
    return struct.pack('<4sIII', b'LZR\0', tokens * 2, len(body), output_size) + flags * repeats + b'\x40' + body


def make_rpk(data, boot_source):
    elf = boot_source.read_bytes()
    rows = rpk._elf_rows(elf)
    for relative, payload in program_image.split(elf).items():
        path = data / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    for _, size, name in rows:
        file = data / rpk.PHYSICAL_PATH / name
        file.parent.mkdir(parents=True, exist_ok=True)
        with file.open('wb') as output:
            output.truncate(size)
            if name.lower().endswith('.lzr'):
                output.write(make_lzr(size, name))
            elif name.startswith('Event/'):
                output.write(hashlib.sha256(name.encode('ascii')).digest()[:size])
    start = len(elf)
    (data / '_disc').mkdir()
    with (data / '_disc/prefix.bin').open('wb') as output:
        output.truncate(rpk.COMPONENT_OFFSET - start)
    layout = data / 'disc.at1layout'
    layout.write_text(
        f'AT1LAY01\n{rpk.COMPONENT_OFFSET + rpk.ARCHIVE_BYTES}\t{"0"*64}\n'
        f'0\t{start}\t{rpk.ELF_SHA256}\tboot.elf\n'
        f'{start}\t{rpk.COMPONENT_OFFSET-start}\t{"0"*64}\t_disc/prefix.bin\n'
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


def build(checkout, output, *, retail=False):
    native = checkout / 'native'
    rt = checkout / 'upstream/runtime/runtime'
    iop = rt / 'src/iop'
    core = rt.parent / 'core/runtime'
    if not (core / 'src/os.cpp').is_file():
        core = rt
    # Historical comparisons may predate extraction; compile each measured checkout's owner.
    audio = core / 'src/iop' if (core / 'src/iop/native_adx.cpp').is_file() else iop
    common = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-pthread', '-O3', '-DNDEBUG',
              '-I' + str(native), '-I' + str(iop), '-I' + str(rt / 'include'),
              '-I' + str(core / 'include'), '-I' + str(core / 'src'), '-I' + str(core / 'src/iop'),
              native / 'at1_game_data_layout.cpp', audio / 'native_adx.cpp']
    subprocess.run([*common, PROJECT / 'tests/resources/asset_io_bench.cpp', '-o', output / 'files'], check=True)
    # Its disc adapter follows the opened-file API of the measured checkout.
    subprocess.run([*common, checkout / 'tests/audio/native_mono_archive_cpu.cpp',
                    iop / 'at1_mono_audio.cpp', iop / 'native_lossless_game.cpp', audio / 'native_lossless_music.cpp',
                    '-o', output / 'mono'], check=True)
    if retail:
        subprocess.run([*common, '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-I'+str(rt/'src'), '-I'+str(rt.parent/'host'),
                        PROJECT/'tests/resources/asset_bank_bench.cpp', rt/'src/disc.cpp', core/'src/os.cpp',
                        iop/'at1_ezmidi_bank.cpp', '-o', output/'banks'],check=True)


def retail_inputs(data):
    from at1_iso_root import SOURCE_INDEX_SHA256
    layout = data / 'disc.at1layout'
    if hashlib.sha256(layout.read_bytes()).hexdigest() != SOURCE_INDEX_SHA256:
        raise ValueError('retail layout digest does not match')
    audio = data / 'audio'
    # Choose one complete looped stereo cue deterministically. The full-track
    # workload publishes every sample and includes playback over its loop end.
    looped = []
    for path in (audio / 'STREAM/STREAM.AFS').glob('*.adx'):
        with path.open('rb') as track:
            header = track.read(62)
        if len(header) == 62 and struct.unpack_from('>I', header, 36)[0] == 1:
            looped.append((struct.unpack_from('>I', header, 12)[0], path))
    if not looped:
        raise ValueError('no installed looped stereo ADX track')
    return layout, audio, min(looped)[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--candidate', type=Path, default=PROJECT)
    parser.add_argument('--pairs', type=int, default=7)
    parser.add_argument('--game-data', type=Path, help='read-only installed retail component directory')
    args = parser.parse_args()
    if args.pairs < 1:
        parser.error('--pairs must be positive')
    timings = {'baseline': [], 'candidate': []}
    hashes = {}
    revisions = {}
    with tempfile.TemporaryDirectory(prefix='at1-assets-') as folder:
        data = Path(folder)
        if args.game_data:
            layout, audio, track = retail_inputs(args.game_data.resolve())
        else:
            layout = make_rpk(data, args.baseline / 'game-data/boot.elf')
            audio = data
            make_sse(audio / 'SSE', 131072)
            track = data / 'stereo.adx'
            track.write_bytes(make_adx(131087, 2))
        names = [name for _, _, name in rpk._elf_rows(program_image.read_directory(layout.parent))
                 if name.lower().endswith('.lzr')]
        roster = data / 'lzr-roster.txt'
        roster.write_text(''.join(name + '\n' for name in names), encoding='ascii')
        for side in timings:
            checkout = getattr(args, side).resolve()
            revisions[side] = subprocess.check_output(['git', '-C', checkout, 'rev-parse', 'HEAD'], text=True).strip()
            (data / side).mkdir()
            build(checkout, data / side, retail=bool(args.game_data))
        for n in range(args.pairs):
            for side in (list(timings) if n % 2 == 0 else reversed(timings)):
                result = {}
                workloads=[('files', [layout, track]), ('mono', ['--benchmark-retail' if args.game_data else '--benchmark-replay', audio])]
                if args.game_data:workloads.append(('banks',[layout.parent]))
                for exe, inputs in workloads:
                    witness = data / (exe + '.bin')
                    command = [data / side / exe, *inputs, witness]
                    if exe == 'files':
                        command.append(roster)
                    before = resource.getrusage(resource.RUSAGE_CHILDREN)
                    text = subprocess.check_output(command, text=True, timeout=180)
                    after = resource.getrusage(resource.RUSAGE_CHILDREN)
                    result[exe + '_process_cpu_ms'] = 1000 * (
                        after.ru_utime - before.ru_utime + after.ru_stime - before.ru_stime)
                    for line in text.splitlines():
                        key, value = line.split()
                        result[key] = float(value)
                    with witness.open('rb') as output:
                        digest = hashlib.file_digest(output, 'sha256').hexdigest()
                    if hashes.setdefault(exe, digest) != digest:
                        raise RuntimeError(f'{side} {exe} returned different output')
                timings[side].append(result)
    median = {side: {k: statistics.median(row[k] for row in rows) for k in rows[0]}
              for side, rows in timings.items()}
    print(json.dumps({'sha': revisions, 'inputs': 'retail' if args.game_data else 'synthetic',
                      'stereo_track': track.name, 'rpk_lzr_assets': len(names),
                      'output_sha256': hashes, 'runs_ms': timings, 'median_ms': median},
                     indent=2))


if __name__ == '__main__':
    main()
