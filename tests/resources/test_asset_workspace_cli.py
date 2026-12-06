"""Exercise an author's export, edit and inspection workflow through shipped commands."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

import pytest

TOOLS = Path(__file__).resolve().parents[2] / "tools"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def cli(name, *args, accepted=True, stdin=None):
    result = subprocess.run([sys.executable, TOOLS / (name + ".py"), *args],
                            input=stdin, capture_output=True, text=True, timeout=30)
    if accepted:
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout) if result.stdout.strip() else None
    assert result.returncode != 0, result.stdout


def make_archive(root, fault=None):
    panel = bytearray(80)
    panel[:5] = b"TIM2\x04"
    struct.pack_into("<H", panel, 6, 1)
    struct.pack_into("<IIIHH", panel, 16, 64, 0, 16, 48, 0)
    struct.pack_into("<4BHH", panel, 32, 0, 1, 0, 3, 2, 2)
    text = b"independent source bytes"
    bits = 2 * len(text)
    compressed = b"LZR\0" + struct.pack("<III", bits, len(text), len(text)) + bytes((bits + 7)//8) + text
    if fault == "truncation":
        compressed = compressed[:-1]
    second = {"traversal": "../escape.lzr", "reserved": "COM1.bin.lzr"}.get(fault, "ui/label.bin.lzr")
    rows = []
    source = bytearray()
    for name, codec, payload, decoded in [("ui/panel.tm2", "identity", panel, panel),
                                          (second, "LZR", compressed, text)]:
        ancestry = ["RPK.BIN", "fpack/ui.fp"]
        identifier = json.dumps(["at1-resource-path-v1", ancestry, name], separators=(",", ":"))
        rows.append(dict(asset_id="at1:" + digest(identifier.encode()), container_path=ancestry,
                         archive_path=name, logical_name=name, original_path=ancestry[-1], kind="opaque",
                         source=dict(byte_offset=len(source), size=len(payload), sha256=digest(payload)),
                         decoded=dict(codec=codec, size=len(decoded), sha256=digest(decoded))))
        source.extend(payload)
    if fault == "decoded-digest":
        rows[1]["decoded"]["sha256"] = "0" * 64
    if fault == "encoded-digest":
        rows[1]["source"]["sha256"] = "0" * 64
    archive = root / "RPK.BIN"
    archive.write_bytes(source)
    catalog = root / "catalog.json"
    catalog.write_text(json.dumps(dict(format="at1-asset-registry-v1", schema_version=1,
                                       source_binding=dict(rpk_sha256=digest(source)), assets=rows)))
    return archive, catalog, [row["asset_id"] for row in rows], bytes(panel), text


def export(root, archive, catalog, ids, *, accepted=True):
    cli("asset_directory", "--source", archive, "--catalog", catalog, "--output", root / "edit",
        *(arg for key in ids for arg in ("--asset-id", key)), accepted=accepted)


def test_edit_and_inspect_selected_assets(tmp_path):
    archive, catalog, ids, panel, text = make_archive(tmp_path)
    original = archive.read_bytes()
    preflight = cli("asset_preflight", "--catalog", catalog, "--prefix", "ui/")
    assert cli("asset_preflight", "--catalog", "-", "--prefix", "ui/", stdin=catalog.read_text()) == preflight
    for invalid in ["", "[]", '{"format":1,"format":2}', " " * ((8 << 20) + 1)]:
        cli("asset_preflight", "--catalog", "-", "--prefix", "ui/", stdin=invalid, accepted=False)
    assert preflight["metadata_selection_valid"] and preflight["selected"] == 2
    assert preflight["decoded_bytes"] == len(panel) + len(text)
    export(tmp_path, archive, catalog, ids)
    workspace = tmp_path / "edit"
    args = ("--workspace", workspace, "--catalog", catalog)
    manifest = json.loads((workspace / "workspace.json").read_text())
    files = {row["asset_id"]: workspace / row["file"] for row in manifest["assets"]}
    assert [files[key].read_bytes() for key in ids] == [panel, text]
    initial = cli("asset_workspace_inspection", *args)
    assert [row["inspection"]["status"] for row in initial["assets"]] == ["envelope_inspected", "unrecognized"]
    files[ids[0]].write_bytes(b"TIM2")
    files[ids[1]].unlink()
    audit = cli("asset_workspace_audit", *args)
    assert (audit["digest_changed"], audit["missing"]) == (1, 1)
    assert audit["assets"][0]["captured_sha256"] == digest(b"TIM2")
    inspection = cli("asset_workspace_inspection", *args)
    assert [row["inspection"]["status"] for row in inspection["assets"]] == ["malformed_envelope", "missing"]
    export(tmp_path, archive, catalog, ids, accepted=False)
    assert files[ids[0]].read_bytes() == b"TIM2" and not files[ids[1]].exists()
    assert archive.read_bytes() == original
    files[ids[1]].symlink_to(archive)
    for command in ("asset_workspace_audit", "asset_workspace_inspection"):
        cli(command, *args, accepted=False)
    assert archive.read_bytes() == original


@pytest.mark.parametrize("fault", ["truncation", "encoded-digest", "decoded-digest", "traversal", "reserved"])
def test_rejected_export_leaves_no_workspace(tmp_path, fault):
    archive, catalog, ids, _, _ = make_archive(tmp_path, fault)
    source = archive.read_bytes()
    export(tmp_path, archive, catalog, ids, accepted=False)
    assert not (tmp_path / "edit").exists()
    assert not (tmp_path / "escape").exists()
    assert not list(tmp_path.rglob("workspace.json"))
    assert archive.read_bytes() == source
