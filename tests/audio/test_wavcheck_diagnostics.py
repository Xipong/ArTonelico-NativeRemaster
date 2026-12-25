"""Diagnostic CLI accepts silent and empty source ranges without hiding warnings."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import wave

import pytest

SCRIPT = Path(__file__).resolve().parents[2] / "upstream/runtime/scripts/wavcheck.py"


def test_wavcheck_missing_metrics_and_final_full_window(tmp_path):
    pytest.importorskip("numpy")
    path = tmp_path / "synthetic.wav"
    with wave.open(str(path), "wb") as stream:
        stream.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        # Nonconstant left, silent right, exactly one complete spectral window.
        stream.writeframes(b"".join(struct.pack("<hh", i % 16384, 0) for i in range(4096)))

    def check(*args):
        return subprocess.run([sys.executable, str(SCRIPT), str(path), *args],
                              capture_output=True, text=True, check=True).stdout

    plain = check()
    assert "correlation n/a" in plain and "one channel is silent" in plain
    assert "CHECK" in plain
    report = json.loads(check("--json"))
    assert report["stereo"]["correlation"] is None
    assert report["spectrum"] is not None

    plain = check("--from", "1")
    assert "level n/a dBFS" in plain and "CHECK" in plain
    report = json.loads(check("--from", "1", "--json"))
    assert report["seconds"] == 0
    assert all(c["rms_dbfs"] is None and c["peak_dbfs"] is None
               for c in report["channels"])
