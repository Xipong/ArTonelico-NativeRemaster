"""Synthetic format/consumer tests; optional real-input corpus gate via AT1_SOURCE_ROOT."""
import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / "tools/artonelico_resources.py"
spec = importlib.util.spec_from_file_location("artonelico_resources", TOOL)
at = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = at
spec.loader.exec_module(at)


def event(raw=b"\x82\x60\0", choices=(b"\x82\x61\0",), padding_byte=0xA5):
    # Preserve unknown high half of fifth field; no guessed enum semantics.
    header = struct.pack("<6I", 1, 2, 3, 77, 0x1234FFFF, len(raw))
    data = struct.pack("<I", 1) + header + raw + bytes([padding_byte]) * (4 - len(raw) % 4)
    data += struct.pack("<3I", 2, 0x7FFFF028, 0x12345678)
    data += struct.pack("<2I", 1, 0x7FFFF03F)
    data += struct.pack("<2I", 1, len(choices))
    for value in choices:
        # Retail loader 0x195fc0..0x195fd8 advances to the NEXT word,
        # including four extra bytes when the NUL-inclusive length is 4n.
        data += struct.pack("<I", len(value)) + value + b"\0" * (4 - len(value) % 4)
    return data


def fake_elf(entries, table=0x100, base=0x100000):
    data = bytearray(0x1000)
    data[:7] = b"\x7fELF\x01\x01\x01"
    struct.pack_into("<HHI", data, 16, 2, 8, 1)
    struct.pack_into("<H", data, 40, 52)
    struct.pack_into("<I", data, 28, 52)
    struct.pack_into("<HH", data, 42, 32, 1)
    struct.pack_into("<8I", data, 52, 1, 0, base, base, len(data), len(data), 7, 4096)
    cursor = 0x600
    for i, entry in enumerate(entries):
        name = entry.name.encode("ascii") + b"\0"
        data[cursor:cursor+len(name)] = name
        struct.pack_into("<3I", data, table+i*12, base+cursor, entry.sector, entry.size)
        cursor += len(name)
    return bytes(data)


def synthetic_root(root):
    payload = event()
    second = event("テスト".encode("cp932") + b"\0", ())
    entries = [at.Entry("Event/1.evd", 0, len(payload)), at.Entry("Event/2.evd", 1, len(second))]
    rpk = payload + b"\0" * (2048-len(payload)) + second
    (root/"RPK.BIN").write_bytes(rpk)
    (root/"RPK.ID").write_text("".join(f'\t{{ "{e.name}", {e.sector}, {e.size}, }},\n' for e in entries), encoding="ascii")
    (root/"SLPS_256.04").write_bytes(fake_elf(entries))
    return entries


class ElfSourceTests(unittest.TestCase):
    entries = [at.Entry("Event/start.evd", 0, 20), at.Entry("Event/end.evd", 1, 12)]

    def test_exact_mappings_and_nonempty_spans(self):
        raw = fake_elf(self.entries, base=0x700000)
        image = at.ElfImage(raw)
        self.assertEqual(image.address(0x120, 10), 0x700120)
        self.assertEqual(image.offset(0x700fff, 1), 0xfff)
        self.assertEqual(at.read_fp_index(image, 0x100, 2, 4096), at.read_elf_index(raw, 4096))
        for start, size in ((-1, 1), (0, 0), (False, 1), (1, True), (0xfff, 2)):
            with self.subTest(start=start, size=size), self.assertRaises(ValueError):
                image.address(start, size)
        with self.assertRaises(at.FormatError):
            at.read_elf_index(raw, 4096, [])

    def test_alias_or_bss_shadow_is_rejected_at_admission(self):
        for offset, base, size in ((0x700, 0x110000, 32), (0xa00, 0x100600, 32),
                                   (0xa00, 0x100600, 0), (0xa00, 0x1008ff, 1)):
            data = bytearray(fake_elf(self.entries))
            struct.pack_into("<H", data, 44, 2)
            struct.pack_into("<II", data, 52+16, 0x800, 0x900)
            struct.pack_into("<8I", data, 84, 1, offset, base, base, size, 32, 7, 1)
            with self.subTest(offset=offset, base=base, size=size), self.assertRaisesRegex(ValueError, "overlap"):
                at.ElfImage(data)

    def test_table_and_name_scans_are_local_to_each_segment(self):
        data = bytearray(fake_elf(self.entries))
        struct.pack_into("<H", data, 44, 2)
        struct.pack_into("<8I", data, 52, 1, 0x100, 0x200000, 0, 24, 24, 7, 1)
        struct.pack_into("<8I", data, 84, 1, 0x600, 0x100600, 0, 128, 128, 7, 1)
        data[0x5ff] = ord("z")  # not part of the mapped name
        before = at.read_elf_index(data, 4096, self.entries)
        self.assertEqual([row.name for row in before], [row.name for row in self.entries])
        # File-adjacent rows at unrelated virtual addresses are two fragments.
        struct.pack_into("<H", data, 44, 3)
        struct.pack_into("<II", data, 52+16, 12, 12)
        struct.pack_into("<8I", data, 116, 1, 0x10c, 0x300000, 0, 12, 12, 7, 1)
        for expected in (self.entries, None):
            with self.subTest(expected=expected), self.assertRaises(at.FormatError):
                at.read_elf_index(data, 4096, expected)

    def test_resource_names_and_tables_cannot_escape_mapped_data(self):
        # The file still contains the bytes. Cut just the last terminator
        # out of PT_LOAD, or move the table to the non-loaded file tail.
        for table, limit in ((0x100, 0x600 + sum(len(e.name)+1 for e in self.entries)-1),
                             (0x900, 0x800)):
            data = bytearray(fake_elf(self.entries, table=table))
            struct.pack_into("<I", data, 52+16, limit)
            with self.subTest(table=table), self.assertRaises(at.FormatError):
                at.read_elf_index(data, 4096, self.entries)
            with self.subTest(table=table), self.assertRaises(at.FormatError):
                at.read_fp_index(data, table, 2, 4096)


class CompressionTests(unittest.TestCase):
    def test_all_four_modes_and_overlapping_backreference(self):
        # literal A; literal-run BC; RLE DDD; distance=3 length=3 adds DDD.
        payload = b"A" + b"\x02BC" + b"\x03D" + b"\x00\x33"
        stream = b"LZR\0" + struct.pack("<3I", 8, len(payload), 9) + b"\x1b" + payload
        self.assertEqual(at.decompress_lzr(stream), b"ABCDDDDDD")
        payload = b"A\x00\x15"  # distance=1, overlapping length=5
        stream = b"LZR\0" + struct.pack("<3I", 4, 3, 6) + b"\x30" + payload
        self.assertEqual(at.decompress_lzr(stream), b"AAAAAA")

    def test_reject_corrupt_sizes_backrefs_and_bombs(self):
        for stream in [b"bad", b"LZR\0" + struct.pack("<3I", 2, 2, 1) + b"\xc0\x00\x01",
                       b"LZR\0" + struct.pack("<3I", 2, 1, 0xFFFFFFFF) + b"\x00A",
                       b"LZR\0" + struct.pack("<3I", 2, 2, 1) + b"\x00A"]:
            with self.subTest(stream=stream), self.assertRaises(at.FormatError):
                at.decompress_lzr(stream)


class ResourceCommands(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.source = self.work / "disc"
        self.source.mkdir()
        synthetic_root(self.source)

    def command(self, name, output, *args, success=True):
        source = [] if name in ("compare", "overlay-template") else ["--root", self.source]
        result = subprocess.run([sys.executable, TOOL, name, "--out", output, *source, *args],
                                text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0 if success else 2, result.stderr)
        if success:
            return json.loads(result.stdout)
        self.assertTrue(result.stderr)
        return result.stderr

    def test_extract_edit_and_rebuild_a_dialogue(self):
        archive = self.source / "RPK.BIN"
        original_archive = archive.read_bytes()
        catalog_path = self.work / "catalog.json"
        self.command("catalog", catalog_path)
        catalog = json.loads(catalog_path.read_text())
        self.assertEqual([r["source_text"] for r in catalog["records"]], ["Ａ", "Ｂ", "テスト"])
        row = catalog["records"][0]
        extracted = self.work / "extracted"
        self.command("extract", extracted)
        self.assertEqual((extracted / "Event/1.evd").read_bytes(), event())
        self.command("extract", extracted, success=False)
        overlay_path = self.work / "translation.json"
        self.command("overlay-template", overlay_path, "--catalog", catalog_path)
        overlay = json.loads(overlay_path.read_text())
        target = {"source_sha256": row["source_sha256"], "segments": [{"kind": "text", "text": "テスト"}]}
        overlay["targets"][row["id"]] = target
        overlay_path.write_text(json.dumps(overlay))
        rebuilt = self.work / "rebuilt"
        self.assertEqual(self.command("rebuild-evd", rebuilt, "--overlay", overlay_path)["rebuilt_evd"], 1)
        self.assertEqual((rebuilt / "Event/1.evd").read_bytes(), event("テスト".encode("cp932") + b"\0", padding_byte=0))
        self.assertFalse((rebuilt / "Event/2.evd").exists())
        target["segments"][0]["text"] = "Привет"
        overlay_path.write_text(json.dumps(overlay))
        self.command("validate-overlay", self.work / "native.json", "--overlay", overlay_path)
        refused = self.work / "refused"
        self.command("rebuild-evd", refused, "--overlay", overlay_path, success=False)
        target["source_sha256"] = "0" * 64
        overlay_path.write_text(json.dumps(overlay))
        self.assertIn("drift", self.command("validate-overlay", refused, "--overlay", overlay_path, success=False))
        self.assertFalse(refused.exists())
        self.assertEqual(archive.read_bytes(), original_archive)

    def test_word_aligned_dialogue_and_multiple_choices_round_trip(self):
        for length in range(1, 9):
            with self.subTest(length=length):
                text = b"A" * (length - 1) + b"\0"
                payload = event(text, (text, b"NEXT\0"))
                entries = [at.Entry("Event/1.evd", 0, len(payload))]
                (self.source / "RPK.BIN").write_bytes(payload)
                (self.source / "RPK.ID").write_text(f'{{ "Event/1.evd", 0, {len(payload)}, }},\n')
                (self.source / "SLPS_256.04").write_bytes(fake_elf(entries))
                receipt = self.command("roundtrip", self.work / f"receipt-{length}.json")
                self.assertEqual((receipt["dialogue"], receipt["choice"]), (1, 2))
                expected = hashlib.sha256(b"Event/1.evd\0" + hashlib.sha256(payload).digest()).hexdigest()
                self.assertEqual(receipt["evd_corpus_sha256"], expected)

    def test_index_agreement_and_invalid_archives(self):
        left, right = self.work / "disc.json", self.work / "elf.json"
        self.command("index", left)
        self.command("index", right, "--elf-only")
        indexed, discovered = (json.loads(p.read_text()) for p in (left, right))
        self.assertEqual(indexed["entries"], discovered["entries"])
        self.assertEqual(indexed["binding"], discovered["binding"])
        index = self.source / "RPK.ID"
        for invalid in ('{ "../escape.evd", 0, 1, },', '{ "Event/1.evd", 0, 99999, },', 'broken'):
            index.write_text(invalid)
            refused = self.work / "refused"
            self.command("extract", refused, success=False)
            self.assertFalse(refused.exists())

    def test_compare_marks_ambiguous_records_and_changed_commands(self):
        left, right = self.work / "catalog.json", self.work / "modified.json"
        self.command("catalog", left)
        for kind in ("same", "moved", "duplicate", "changed-vm"):
            with self.subTest(kind=kind):
                document = json.loads(left.read_text())
                first = document["records"][0]
                original_id = first["id"]
                if kind in ("moved", "duplicate"):
                    inserted = copy.deepcopy(first)
                    if kind == "moved":
                        inserted["header_words"][3] += 1
                        first.update(id="Event/1.evd:dialogue/1", record="dialogue/1")
                    else:
                        inserted["id"] += "-duplicate"
                    document["records"].insert(0, inserted)
                elif kind == "changed-vm":
                    document["resources"][0]["command_sha256"][0] = "0" * 64
                right.write_text(json.dumps(document))
                output = self.work / (kind + ".json")
                self.command("compare", output, "--left", left, "--right", right)
                report = json.loads(output.read_text())
                if kind in ("same", "moved"):
                    row = next(row for row in report["candidates"] if row["left_id"] == original_id)
                    self.assertEqual(row["right_id"], first["id"])
                else:
                    self.assertIn(original_id, [row["left_id"] for row in report["unresolved_left"]])


@unittest.skipUnless(os.environ.get("AT1_SOURCE_ROOT"),"Set AT1_SOURCE_ROOT for read-only real corpus")
class RealCorpusTests(unittest.TestCase):
    def test_entire_available_build_noop_and_index_agreement(self):
        source=at.Source(Path(os.environ["AT1_SOURCE_ROOT"]))
        elf_only=at.Source(source.root,elf_only=True)
        self.assertEqual(source.binding,elf_only.binding)
        self.assertEqual(source.entries,elf_only.entries)
        total=0
        for entry,parsed in source.events():
            self.assertEqual(at.rebuild_evd(parsed),parsed.raw,entry.name)
            total+=len(parsed.records)
        self.assertGreater(total,0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
