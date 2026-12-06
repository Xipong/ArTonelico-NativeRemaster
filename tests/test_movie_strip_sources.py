"""Read the advertised sizes and names of retail movies through the inspection CLI."""
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

TOOL = Path(__file__).resolve().parents[1] / "tools/inspect_movie_strip_sources.py"


def movies(*args):
    elf = os.environ.get("AT1_ELF") or os.environ.get("AT1_RETAIL_ELF")
    if not elf:
        pytest.skip("set AT1_ELF to the pinned retail executable")
    directory = os.environ.get("AT1_MOVIE_STRIP_ASSETS")
    command = [sys.executable, TOOL, "--elf", elf, *(["--movies", directory] if directory else []), *args]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


def test_retail_movie_strip_descriptors():
    rows = {row["name"]: row for row in movies()["movies"]}
    assert rows["movie/AT_OP01.sfd"]["decoded_size"] == [640, 448]
    for index in range(1, 8):
        assert rows[f"movie/op/OP_roll{index}.sfd"]["decoded_size"] == [320, 224]


def test_complete_retail_sfd_catalog():
    catalog = movies("--all-records")["source_catalog"]
    records = catalog["records"]
    assert len(records) == catalog["record_count"] == 104
    assert len({r["name"].upper() for r in records}) == catalog["unique_keys"] == 102
    assert sum(r["count"] for r in catalog["profiles"]) == 104
    if os.environ.get("AT1_MOVIE_STRIP_ASSETS"):
        assert all(record["mpeg_header"] for record in records)
