"""The files recorded for the label producer can decode an LZR asset in isolation."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_windows


def test_relocated_resource_reader_decodes_lzr(tmp_path):
    for member in build_windows.texture_label_source_files(ROOT):
        target = tmp_path / member
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / member, target)
    # A single literal followed by an overlapping five-byte back reference.
    asset = tmp_path / "resource.lzr"
    asset.write_bytes(b"LZR\0" + struct.pack("<III", 4, 3, 6) + b"\x30A\x00\x15")
    decode = """
import pathlib, sys
sys.path.insert(0, str(pathlib.Path.cwd() / 'tools'))
from artonelico_resources import decompress_lzr
sys.stdout.buffer.write(decompress_lzr(pathlib.Path('resource.lzr').read_bytes()))
"""
    output = subprocess.check_output([sys.executable, "-I", "-B", "-c", decode], cwd=tmp_path)
    assert output == b"AAAAAA"
