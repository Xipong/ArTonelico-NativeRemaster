"""Compare PCM captured by the SDL callback with independently generated samples."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import wave

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import build, RUNTIME


@pytest.fixture(scope="module")
def host(tmp_path_factory):
    exe = tmp_path_factory.mktemp("audio-host") / "host"
    iop = RUNTIME / "runtime/src/iop"
    build(exe, Path(__file__).with_name("audio_hd_adma_host_cpu.cpp"), RUNTIME / "core/host/stretch.cpp",
          RUNTIME / "core/runtime/src/iop/spu2.cpp", iop / "native_lossless_music.cpp",
          sanitize=True, unicode_main=True)
    return exe


@pytest.mark.parametrize("bits", [16, 24])
@pytest.mark.parametrize("codec", ["wav", "flac"])
def test_pcm16_and_pcm24_through_host_callback(host, tmp_path, bits, codec):
    samples = []
    for frame in range(2304):
        if bits == 16:
            samples.extend([(frame * 71) % 65536 - 32768, 32767 - (frame * 43) % 65536])
        else:
            samples.extend([(frame * 65537) % 16777216 - 8388608, 8388607 - (frame * 17171) % 16777216])
    if bits == 24:
        samples[:8] = [-8388608, 8388607, -384, 384, -128, 128, -129, 129]
    raw = b"".join(v.to_bytes(bits // 8, "little", signed=True) for v in samples)
    expected = samples if bits == 16 else [min(32767, max(-32768, round(v / 256))) for v in samples]
    pcm = tmp_path / "expected.pcm"
    pcm.write_bytes(struct.pack(f"<{len(expected)}h", *expected))
    source = tmp_path / "HD stereo.wav"
    with wave.open(str(source), "wb") as wav:
        wav.setparams((2, bits // 8, 48000, 0, "NONE", "not compressed"))
        wav.writeframes(raw)
    if codec == "flac":
        encoder = shutil.which("ffmpeg")
        if not encoder:
            pytest.skip("ffmpeg required to author a lossless FLAC fixture")
        target = tmp_path / "音楽.flac"
        subprocess.run([encoder, "-nostdin", "-v", "error", "-i", source, "-c:a", "flac", target],
                       check=True, timeout=30)
        source = target
    for lane in ("direct", "adma"):
        subprocess.run([host, source, pcm, lane], check=True, timeout=15)
