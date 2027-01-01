"""Source-bound mono voice and SSE lifetime on the production audio clock."""

import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import wave

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, run_native, runtime_core
sys.path.insert(0, str(ROOT / 'tools'))
from aot_stage import require_retail_elf
from benchmark_native_asset_io import make_adx, make_sse


RUNTIME = ROOT / 'upstream/runtime/runtime'
IOP = RUNTIME / 'src/iop'
native_mono_fixture = NativeProgram(
    sources=('tests/audio/native_mono_archive_cpu.cpp', 'native/at1_game_data_layout.cpp',
             IOP / 'at1_mono_audio.cpp', runtime_core() / 'runtime/src/iop/native_adx.cpp',
             IOP / 'native_lossless_game.cpp', runtime_core() / 'runtime/src/iop/native_lossless_music.cpp'),
    includes=('native', RUNTIME / 'include', IOP),
    flags=('-O1', '-g', '-pthread', *SANITIZERS),
).fixture()


def run_mono(binary, *args, timeout=30):
    run_native(binary, *args, timeout=timeout, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


@pytest.mark.parametrize('mode', ['ready', 'error', 'checkpoint', 'mount'])
def test_synchronous_prefix_waits_at_vblank_without_stalling_host(tmp_path, native_mono_fixture, mode):
    make_sse(tmp_path / 'SSE', 32 * 64)
    run_mono(native_mono_fixture, '--synchronous-prefix', tmp_path, mode)


def test_replayed_mono_uses_current_member_bytes(tmp_path, native_mono_fixture):
    make_sse(tmp_path / 'SSE', 32 * 64)
    run_mono(native_mono_fixture, '--replay', tmp_path)


@pytest.mark.parametrize('rate', [24000, 44100])
def test_mono_resampling_matches_phase_and_final_carry(tmp_path, native_mono_fixture, rate):
    make_sse(tmp_path / 'SSE', 32 * 64 + 13)
    with (tmp_path / 'SSE/SSE.AFS').open('r+b') as archive:
        archive.seek(2048 + 8)
        archive.write(struct.pack('>I', rate))
    run_mono(native_mono_fixture, '--mono-resampling', tmp_path)


def test_stalled_archive_preserves_music_refills(tmp_path, native_mono_fixture):
    make_sse(tmp_path / 'SSE', 32 * 64)
    (tmp_path / 'music.adx').write_bytes(make_adx(131087, 2))
    run_mono(native_mono_fixture, '--stalled-archive', tmp_path)


def windowed_music(tmp_path, *, header_only=False, first=None):
    # Put two 4096-frame chunks on opposite sides of the reader's 64 KiB
    # window. Looping back makes the third refill observable at the file.
    frames = 8192
    data = make_adx(frames, 2)
    old = struct.unpack_from('>H', data, 2)[0] + 4
    if first is None:
        first = 65536 if header_only else 65536 - (frames // 2 // 32) * 36
    track = bytearray(first) + data[old:]
    track[:56] = data[:56]
    struct.pack_into('>H', track, 2, first - 4)
    struct.pack_into('>IIIII', track, 36, 1, 0, first, frames, len(track))
    track[first - 6:first] = b'(c)CRI'
    (tmp_path / 'music.adx').write_bytes(track)


@pytest.mark.parametrize('case', ['ok', 'fail-first', 'truncated'])
def test_voice_and_music_restore_share_admission(tmp_path, native_mono_fixture, case):
    make_sse(tmp_path / 'SSE', 32 * 64)
    windowed_music(tmp_path)
    run_mono(native_mono_fixture, '--parallel-voice-restore', tmp_path, case)


@pytest.mark.parametrize('which', ['second-page', 'both-cues'])
def test_music_restore_awaits_only_initial_pcm_per_live_lane(tmp_path, native_mono_fixture, which):
    windowed_music(tmp_path)
    run_mono(native_mono_fixture, '--stalled-music-restore', tmp_path, which)


@pytest.mark.parametrize('phase', ['header', 'refill'])
def test_music_start_independent_of_other_live_lane(tmp_path, native_mono_fixture, phase):
    # The event read is held until the field cue has published real PCM.
    # Both phases use a looping ADX with 4096-frame chunks on separate pages.
    windowed_music(tmp_path)
    run_mono(native_mono_fixture, '--music-start-isolation', tmp_path, phase)


@pytest.mark.parametrize('phase', ['prefetch', 'ready', 'pack-prefetch', 'pack-ready',
                                  'delay', 'error', 'short', 'remount', 'refill'])
def test_resident_first_music_block(tmp_path, native_mono_fixture, phase):
    if phase.startswith('pack-'):
        # A replacement for another cue must not defer an already resident ADX.
        with wave.open(str(tmp_path / 'other.wav'), 'wb') as sound:
            sound.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
            sound.writeframes(struct.pack('<hh', 101, -202) * 256)
        (tmp_path / 'partial.txt').write_text(
            'AT1_LOSSLESS_MUSIC_V3\n0 17 "other.wav" - - - -\n', encoding='utf-8')
    if phase == 'short':
        # The resident page covers the header, but not a full PCM chunk.
        windowed_music(tmp_path, first=8000)
    else:
        (tmp_path / 'music.adx').write_bytes(make_adx(16384, 2))
    run_mono(native_mono_fixture, '--first-music-block', tmp_path, phase)


def test_music_restore_preserves_damaged_flac_handoff(tmp_path, native_mono_fixture):
    if not (ffmpeg := shutil.which('ffmpeg')):
        pytest.skip('ffmpeg required to encode the truncated FLAC fixture')
    frames = 4 * 4096
    track = make_adx(frames, 2)
    struct.pack_into('>IIIII', track, 36, 0, 0, 0, 0, 0)
    (tmp_path / 'music.adx').write_bytes(track)
    flac = tmp_path / 'cue.flac'
    subprocess.run([ffmpeg, '-nostdin', '-v', 'error', '-f', 's16le', '-ar', '48000', '-ac', '2',
                    '-i', 'pipe:0', '-frame_size', '4096', str(flac)], check=True, timeout=30,
                   input=struct.pack('<hh', 101, -202) * frames)
    flac.write_bytes(flac.read_bytes()[:-5])  # only the final page fails validation
    (tmp_path / 'damaged.txt').write_text(
        'AT1_LOSSLESS_MUSIC_V3\n0 61 "cue.flac" - - - -\n', encoding='utf-8')
    run_mono(native_mono_fixture, '--damaged-handoff', tmp_path)


@pytest.mark.parametrize('frames', [8192, 8209])
def test_music_retires_at_exact_or_partial_chunk_end(tmp_path, native_mono_fixture, frames):
    # Disable the loop. The short third chunk reuses the first PCM buffer.
    track = make_adx(frames, 2)
    struct.pack_into('>IIIII', track, 36, 0, 0, 0, 0, 0)
    (tmp_path / 'music.adx').write_bytes(track)
    run_mono(native_mono_fixture, '--music-tail', tmp_path)


def test_released_music_chunk_refills_without_another_mixer_poll(tmp_path, native_mono_fixture):
    windowed_music(tmp_path)
    run_mono(native_mono_fixture, '--music-refill', tmp_path)


def test_replaced_music_does_not_finish_abandoned_refills(tmp_path, native_mono_fixture):
    windowed_music(tmp_path)
    run_mono(native_mono_fixture, '--replace-music-read', tmp_path)


@pytest.mark.parametrize('transition', ['stop', 'replace', 'reset', 'shared-prefix'])
def test_cancelled_music_skips_orphan_decode(tmp_path, native_mono_fixture, transition):
    # Hold the first header-only read after the worker takes its request. The
    # first encoded sample lies outside that 64 KiB page, so decoding obsolete
    # PCM has an observable additional read even when no mixer consumes it.
    windowed_music(tmp_path, header_only=True)
    replacement = bytearray(make_adx(16384, 2))
    header = struct.unpack_from('>H', replacement, 2)[0] + 4
    for block in range(header, len(replacement), 18):
        for sample in range(block + 2, block + 18):
            replacement[sample] ^= 0x77
    (tmp_path / 'replacement.adx').write_bytes(replacement)
    run_mono(native_mono_fixture, '--cancelled-music', tmp_path, transition)


def test_partial_prefix_and_replaced_voice(tmp_path, native_mono_fixture):
    make_sse(tmp_path / 'SSE', 131072)
    run_mono(native_mono_fixture, '--partial-prefix', tmp_path)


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
    run_mono(fixture, media, gain_fixture, *manifests, timeout=60)
