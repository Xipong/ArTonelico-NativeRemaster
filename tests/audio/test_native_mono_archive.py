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


@pytest.fixture(scope='module')
def native_mono_fixture(tmp_path_factory):
    fixture = tmp_path_factory.mktemp('mono-binary') / 'native-mono'
    runtime = ROOT / 'upstream/runtime/runtime'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1', '-g', '-pthread',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        *('-I' + str(path) for path in (ROOT / 'native', runtime / 'include', runtime / 'src/iop')),
        str(ROOT / 'tests/audio/native_mono_archive_cpu.cpp'), str(ROOT / 'native/at1_game_data_layout.cpp'),
        str(runtime / 'src/iop/at1_mono_audio.cpp'),
        *(str(runtime / 'src/iop' / name) for name in ('native_adx.cpp', 'native_lossless_game.cpp', 'native_lossless_music.cpp')),
        '-o', str(fixture),
    ], check=True, timeout=120)
    return fixture


def test_replayed_mono_uses_current_member_bytes(tmp_path, native_mono_fixture):
    folder = tmp_path / 'SSE'
    folder.mkdir()
    samples = 32 * 64
    adx = bytearray(40 + samples // 32 * 18)
    struct.pack_into('>HHBBBBIIHBB', adx, 0, 0x8000, 36, 3, 18, 4, 1, 24000, samples, 500, 4, 0)
    adx[34:40] = b'(c)CRI'
    for block in range(samples // 32):
        start = 40 + block * 18
        struct.pack_into('>H', adx, start, 700 + block)
        adx[start + 2:start + 18] = bytes((block + 17 * n) % 256 for n in range(16))
    count = 190
    catalog = bytearray(8 + count * 8)
    struct.pack_into('<4sI', catalog, 0, b'AFS\0', count)
    with (folder / 'SSE.AFS').open('wb') as archive:
        offset = 2048
        for index in range(count):
            payload = adx if index == 0 else adx[:40]
            struct.pack_into('<II', catalog, 8 + index * 8, offset, len(payload))
            archive.seek(offset)
            archive.write(payload)
            offset = (offset + len(payload) + 2047) // 2048 * 2048
        archive.seek(0)
        archive.write(catalog)
    subprocess.run([native_mono_fixture, '--replay', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_native_mono_archive(tmp_path, request):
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

    fixture = request.getfixturevalue('native_mono_fixture')
    subprocess.run([str(fixture), str(media), str(gain_fixture), *manifests], check=True, timeout=60,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
