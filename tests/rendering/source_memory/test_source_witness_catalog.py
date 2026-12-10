"""Exercise the shared source admissions through real EE stores and RAM resets."""
from pathlib import Path
import subprocess

from retail_render_probe import build_probe, retail_inputs


def test_source_witness_bytes_and_cache_lifetimes(tmp_path):
    _, elf = retail_inputs()
    binary, elf = build_probe(tmp_path / 'source-witnesses', elf,
                              Path(__file__).with_name('source_witness_catalog_cpu.cpp'))
    subprocess.run([binary, elf], check=True, timeout=120)
