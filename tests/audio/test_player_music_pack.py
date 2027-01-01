"""Read a user-authored music pack through the shipped checker in quick and deep modes."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import wave

import pytest

from native_fixture_build import NativeProgram, ROOT, runtime_core


@pytest.fixture(scope="module", params=("checker", "player"))
def check_command(request, tmp_path_factory):
    if request.param == "player":
        path = os.environ.get("AT1_RETAIL_PLAYER")
        if not path:
            pytest.skip("AT1_RETAIL_PLAYER required for packaged CLI")
        player = Path(path).resolve(strict=True)
        return lambda deep, pack: [player, "--check-music-pack-deep" if deep else "--check-music-pack", pack]
    iop = ROOT / "upstream/runtime/runtime/src/iop"
    exe = NativeProgram(
        sources=("tests/audio/native_music_pack_check_cpu.cpp",
                 iop / "native_lossless_game.cpp", runtime_core() / "runtime/src/iop/native_lossless_music.cpp"),
        includes=("upstream/runtime/runtime/include", "native", iop),
        flags=("-O1", "-fsanitize=undefined", "-fno-sanitize-recover=all"),
    ).build(tmp_path_factory.mktemp("music-pack") / "checker")
    return lambda deep, pack: [exe, pack, *(["deep"] if deep else [])]


def check(command, root, track, deep, code):
    pack = root / "manifest.txt"
    pack.write_text("AT1_LOSSLESS_MUSIC_V3\n" + track + "\n", encoding="utf-8")
    result = subprocess.run(command(deep, pack), cwd=root, capture_output=True, text=True, timeout=45)
    assert result.returncode == code, result.stderr + result.stdout
    return json.loads(result.stdout)


def write_wav(filename, bits, frames=20033, rate=48000):
    samples = bytearray()
    for i in range(frames):
        for slope in (7919, 10427):
            sample = (i*slope) % (1 << bits) - (1 << (bits - 1))
            samples.extend(sample.to_bytes(bits//8, "little", signed=True))
    with wave.open(str(filename), "wb") as output:
        output.setparams((2, bits//8, rate, 0, "NONE", "not compressed"))
        output.writeframes(samples)


def test_pack_requires_48khz_even_for_valid_stereo_pcm(check_command, tmp_path):
    track = '0 17 "rate.wav" - - - -'
    write_wav(tmp_path / "rate.wav", 24, frames=64, rate=44100)
    rejected = check(check_command, tmp_path, track, False, 2)
    assert not rejected["valid"] and not rejected["tracks"]
    write_wav(tmp_path / "rate.wav", 24, frames=64, rate=48000)
    accepted = check(check_command, tmp_path, track, True, 0)
    assert accepted["tracks"][0]["verified_prefix_frames"] == 64


@pytest.mark.parametrize("bits", [16, 24])
def test_authored_pack_probes_and_decodes_selected_window(check_command, tmp_path, bits):
    filename = "звук stereo.wav"
    write_wav(tmp_path / filename, bits)
    track = f'0 17 "{filename}" 32 128 100 1000'
    quick = check(check_command, tmp_path, track, False, 0)
    assert quick["tracks"][0]["source_bits"] == bits
    assert quick["tracks"][0]["mixer_bits"] == 16
    assert quick["tracks"][0]["precision_conversion"] == (bits == 24)
    assert not quick["pcm_fully_verified"]
    deep = check(check_command, tmp_path, track, True, 0)
    assert deep["pcm_fully_verified"] and deep["tracks"][0]["verified_prefix_frames"] == 900
    assert not deep["game_binding_verified"] and not deep["playback_qualified"]
    for invalid in [track + "\n" + track, '0 17 "../foreign.wav" - - - -', '0 17 "missing.wav" - - - -']:
        assert not check(check_command, tmp_path, invalid, True, 2)["valid"]
    assert check(check_command, tmp_path, f'1 17 "{filename}" - - - -', False, 3)["candidate_tracks"] == 0


@pytest.mark.parametrize("deep", [False, True])
def test_music_pack_candidates_respect_installed_cue_range(check_command, tmp_path, deep):
    write_wav(tmp_path / "cue.wav", 16, frames=128)
    unavailable = '0 121 "cue.wav" - - - -'
    report = check(check_command, tmp_path, unavailable, deep, 3)
    assert report["valid"] and report["candidate_tracks"] == 0
    assert report["tracks"][0]["reason"] == "member_outside_game_range"
    last = '0 120 "cue.wav" - - - -'
    mixed = check(check_command, tmp_path, last + "\n" + unavailable, deep, 0)
    assert mixed["candidate_tracks"] == 1
    assert [row["candidate"] for row in mixed["tracks"]] == [True, False]


def test_flac_damage_after_loop_is_reported_on_full_decode(check_command, tmp_path):
    encoder = shutil.which("ffmpeg")
    if not encoder:
        pytest.skip("ffmpeg required to author synthetic FLAC")
    source = tmp_path / "source.wav"
    write_wav(source, 24)
    flac = tmp_path / "музыка.flac"
    subprocess.run([encoder, "-nostdin", "-v", "error", "-i", source, "-c:a", "flac", "-frame_size",
                    "1024", flac], check=True, timeout=30)
    track = f'0 17 "{flac.name}"'
    assert check(check_command, tmp_path, track + " - - - -", True, 0)["tracks"][0]["verified_prefix_frames"] == 20033
    encoded = flac.read_bytes()
    for damaged in [encoded[:-30], encoded[:-20] + bytes([encoded[-20] ^ 0x55]) + encoded[-19:]]:
        flac.write_bytes(damaged)
        assert check(check_command, tmp_path, track + " 32 128 - -", False, 0)["valid"]
        deep = check(check_command, tmp_path, track + " 32 128 - -", True, 4)
        assert not deep["pcm_fully_verified"] and deep["tracks"][0]["verified_prefix_frames"] < 20033
        assert check(check_command, tmp_path, track + " - - 100 500", True, 0)["tracks"][0]["verified_prefix_frames"] == 400

@pytest.mark.parametrize("frame_header", ["fff8101800d7", "fff81a180050"])
def test_flac_sample_rate_from_streaminfo(check_command, tmp_path, frame_header):
    # Fixed 192-frame stereo silence, 16-bit, 48 kHz; frame code 0 or 10.
    # A valid STREAMINFO and frame CRCs; no external encoder required.
    streaminfo = bytes.fromhex("664c61438000002200c000c00000000000000bb802f0000000c000000000000000000000000000000000")
    footer = "000000000000c2a4" if frame_header == "fff8101800d7" else "0000000000008d56"
    (tmp_path / "rate.flac").write_bytes(streaminfo + bytes.fromhex(frame_header + footer))
    result = check(check_command, tmp_path, '0 17 "rate.flac" - - - -', True, 0)
    assert result["pcm_fully_verified"] and result["tracks"][0]["verified_prefix_frames"] == 192
