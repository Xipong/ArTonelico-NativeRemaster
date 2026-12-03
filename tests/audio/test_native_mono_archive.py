"""Source-bound mono voice and SSE lifetime on the production audio clock."""

import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import wave

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_audio_units as source


def test_native_mono_archive(tmp_path):
    aot = os.environ.get('AT1_GENERATED')
    media = os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not aot or not media:
        pytest.skip('set AT1_GENERATED to raw retail AOT and AT1_INSTALLED_TEST_DATA to the installed layout')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    raw = (Path(aot) / source.MONO_OWNER).read_text()
    image = elf.read_bytes()
    source.validate_mono(raw, image)
    gain_table = source.mono_volume_lut(image)
    assert struct.unpack('<1000I', gain_table) == tuple(int(256 * 10 ** (-i / 200)) for i in range(1000))
    gain_fixture = tmp_path / 'volume.bin'
    gain_fixture.write_bytes(gain_table)
    for pc in (0x1482d0, 0x148348, 0x148628):
        label = f'L_{pc:08X}:\n'
        raw = raw.replace(label, label + f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n')
    active = source.instrument_mono(raw)
    assert 'L_0014812C:' not in active and 'L_00148208:' not in active
    assert 'L_001487AC:' not in active
    assert all(f'at1_mono_audio::{name}' in active for name in ('start', 'control', 'volume', 'heartbeat', 'prefetch'))

    with wave.open(str(tmp_path / 'cue.wav'), 'wb') as sound:
        sound.setnchannels(2)
        sound.setsampwidth(2)
        sound.setframerate(48000)
        sound.writeframes(b''.join(struct.pack('<hh', 1000 + n % 32, -3000 - n % 32)
                                   for n in range(177882)))
    formats = ['wav']
    if ffmpeg := shutil.which('ffmpeg'):
        subprocess.run([ffmpeg, '-nostdin', '-v', 'error', '-i', str(tmp_path / 'cue.wav'),
                        str(tmp_path / 'cue.flac')], check=True, timeout=30)
        formats.append('flac')
    manifests = []
    for extension in formats:
        manifest = tmp_path / f'soundtrack-{extension}.txt'
        manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 120 "cue.{extension}" - - - -\n'
                            f'0 45 "cue.{extension}" - - - -\n', encoding='utf-8')
        manifests.append(str(manifest))

    fixture = tmp_path / 'native-mono'
    runtime = ROOT / 'upstream/runtime/runtime'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1', '-g', '-pthread',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        *('-I' + str(path) for path in (ROOT / 'native', runtime / 'include', runtime / 'src/iop')),
        str(ROOT / 'tests/audio/native_mono_archive_cpu.cpp'), str(runtime / 'src/iop/at1_mono_audio.cpp'),
        *(str(runtime / 'src/iop' / name) for name in ('native_adx.cpp', 'native_lossless_game.cpp', 'native_lossless_music.cpp')),
        '-o', str(fixture),
    ], check=True, timeout=120)
    subprocess.run([str(fixture), str(Path(media) / 'audio'), str(gain_fixture), *manifests], check=True, timeout=60,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
