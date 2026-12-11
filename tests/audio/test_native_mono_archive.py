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
from aot_stage import require_retail_elf
from benchmark_native_asset_io import make_adx, make_sse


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
    make_sse(tmp_path / 'SSE', 32 * 64)
    subprocess.run([native_mono_fixture, '--replay', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_stalled_archive_preserves_music_refills(tmp_path, native_mono_fixture):
    make_sse(tmp_path / 'SSE', 32 * 64)
    (tmp_path / 'music.adx').write_bytes(make_adx(131087, 2))
    subprocess.run([native_mono_fixture, '--stalled-archive', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def windowed_music(tmp_path):
    # Put two 4096-frame chunks on opposite sides of the reader's 64 KiB
    # window. Looping back makes the third refill observable at the file.
    frames = 8192
    data = make_adx(frames, 2)
    old = struct.unpack_from('>H', data, 2)[0] + 4
    first = 65536 - (frames // 2 // 32) * 36
    track = bytearray(first) + data[old:]
    track[:56] = data[:56]
    struct.pack_into('>H', track, 2, first - 4)
    struct.pack_into('>IIIII', track, 36, 1, 0, first, frames, len(track))
    track[first - 6:first] = b'(c)CRI'
    (tmp_path / 'music.adx').write_bytes(track)


def test_released_music_chunk_refills_without_another_mixer_poll(tmp_path, native_mono_fixture):
    windowed_music(tmp_path)
    subprocess.run([native_mono_fixture, '--music-refill', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_replaced_music_does_not_finish_abandoned_refills(tmp_path, native_mono_fixture):
    windowed_music(tmp_path)
    subprocess.run([native_mono_fixture, '--replace-music-read', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


@pytest.mark.parametrize('transition', ['stop', 'replace', 'reset', 'shared-prefix'])
def test_cancelled_music_skips_orphan_decode(tmp_path, native_mono_fixture, transition):
    # Hold the first header-only read after the worker takes its request. The
    # first encoded sample lies outside that 64 KiB page, so decoding obsolete
    # PCM has an observable additional read even when no mixer consumes it.
    frames = 8192
    data = make_adx(frames, 2)
    old = struct.unpack_from('>H', data, 2)[0] + 4
    first = 65536
    track = bytearray(first) + data[old:]
    track[:56] = data[:56]
    struct.pack_into('>H', track, 2, first - 4)
    struct.pack_into('>IIIII', track, 36, 1, 0, first, frames, len(track))
    track[first - 6:first] = b'(c)CRI'
    (tmp_path / 'music.adx').write_bytes(track)
    replacement = bytearray(make_adx(16384, 2))
    header = struct.unpack_from('>H', replacement, 2)[0] + 4
    for block in range(header, len(replacement), 18):
        for sample in range(block + 2, block + 18):
            replacement[sample] ^= 0x77
    (tmp_path / 'replacement.adx').write_bytes(replacement)
    subprocess.run([native_mono_fixture, '--cancelled-music', tmp_path, transition], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_partial_prefix_and_replaced_voice(tmp_path, native_mono_fixture):
    make_sse(tmp_path / 'SSE', 131072)
    subprocess.run([native_mono_fixture, '--partial-prefix', tmp_path], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_native_mono_archive(tmp_path, request):
    aot = os.environ.get('AT1_GENERATED')
    media = os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not aot or not media:
        pytest.skip('set AT1_GENERATED to raw retail AOT and AT1_INSTALLED_TEST_DATA to the installed layout')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    image = require_retail_elf(elf.read_bytes())
    gain_table = image[0x8EF350-0xFF000:0x8F02F0-0xFF000]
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
