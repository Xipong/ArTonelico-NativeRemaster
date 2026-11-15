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
    data[:6] = b"\x7fELF\x01\x01"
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


class IndexTests(unittest.TestCase):
    def test_id_and_elf_crosscheck_and_discovery(self):
        entries = [at.Entry("Event/a.evd", 0, 28), at.Entry("fpack/font.fp", 1, 50)]
        text = b'{ "Event/a.evd", 0, 28, },\n{ "fpack/font.fp", 1, 50, },\n'
        parsed = at.read_id(text, 4096)
        elf = fake_elf(entries)
        bound = at.read_elf_index(elf, 4096, parsed)
        discovered = at.read_elf_index(elf, 4096)
        self.assertEqual(bound, discovered)
        self.assertEqual(bound[0].table_offset, 0x100)
        self.assertEqual([(e.name,e.sector,e.size) for e in bound], [(e.name,e.sector,e.size) for e in entries])

    def test_reject_id_syntax_junk_and_duplicate(self):
        for value in [b'garbage', b'{ "a/b", 0, 1, },oops', b'{ "a/b", 0, 1, },{ "a/b", 1, 1, },']:
            with self.subTest(value=value), self.assertRaises(at.FormatError):
                at.read_id(value, 4096)

    def test_reject_bad_resource_paths(self):
        for name in ["../a", "/a", "a/../b", "a//b", "a\\b", "a/./b", "C:/a"]:
            with self.subTest(name=name), self.assertRaises(at.FormatError):
                at.safe_name(name)

    def test_reject_bounds_and_overlap(self):
        for entries in [[at.Entry("a/b", 1, 1)], [at.Entry("a/b", 0, 2049), at.Entry("a/c", 1, 1)]]:
            with self.assertRaises(at.FormatError):
                at.validate_index(entries, 2048 if len(entries)==1 else 4096)

    def test_reject_elf_drift_and_ambiguous_index(self):
        entries=[at.Entry("a/b",0,1),at.Entry("a/c",1,1)]
        elf=bytearray(fake_elf(entries))
        with self.assertRaises(at.FormatError):
            at.read_elf_index(elf,4096,[at.Entry("a/b",0,2),entries[1]])
        elf[0x200:0x218]=elf[0x100:0x118]
        with self.assertRaises(at.FormatError):
            at.read_elf_index(elf,4096,entries)
        with self.assertRaises(at.FormatError):
            at.read_elf_index(elf,4096)

    def test_reject_non_elf(self):
        with self.assertRaises(at.FormatError):
            at.read_elf_index(b"not an ELF",4096)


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

    def test_explicit_fp_table_and_bad_bounds(self):
        entries = [at.Entry("res/TIM/font/A.tm2.lzr", 0, 20), at.Entry("res/TIM/font/B.tm2.lzr", 1, 20)]
        elf = fake_elf(entries)
        parsed = at.read_fp_index(elf, 0x100, 2, 4096)
        self.assertEqual([e.name for e in parsed], [e.name for e in entries])
        with self.assertRaises(at.FormatError):
            at.read_fp_index(elf, 0x100, 3, 4096)
        with self.assertRaises(at.FormatError):
            at.read_fp_index(elf, len(elf), 2, 4096)


class EvdTests(unittest.TestCase):
    def test_noop_all_dialogue_remainders_and_nonzero_padding(self):
        for length in range(1,9):
            raw=b"A"*(length-1)+b"\0"
            data=event(raw)
            parsed=at.parse_evd(data)
            self.assertEqual(at.rebuild_evd(parsed),data)
            self.assertEqual(parsed.records[0].padding,b"\xA5"*(4-length%4))
            self.assertEqual(parsed.records[0].metadata[-1],0x1234FFFF)

    def test_choice_next_word_alignment_including_exact_multiple(self):
        for length in range(1,9):
            data=event(choices=(b"A"*(length-1)+b"\0",))
            parsed=at.parse_evd(data)
            choice=parsed.records[1]
            self.assertEqual(len(choice.padding),4-length%4)
            self.assertEqual(at.rebuild_evd(parsed),data)

    def test_length_four_choice_does_not_shift_following_choice(self):
        data=event(choices=(b"ABC\0",b"NEXT\0"))
        parsed=at.parse_evd(data)
        first,second=parsed.records[1:]
        self.assertEqual(first.raw,b"ABC\0")
        self.assertEqual(first.padding,b"\0"*4)
        self.assertEqual(second.length_offset,first.text_offset+8)
        self.assertEqual(second.raw,b"NEXT\0")
        self.assertEqual(at.rebuild_evd(parsed),data)

    def test_rebuilt_length_four_choice_keeps_extra_word_and_vm(self):
        original=at.parse_evd(event(choices=(b"X\0",b"Y\0")))
        changed=at.parse_evd(at.rebuild_evd(original,{"choice/0/0":b"ABC\0"}))
        self.assertEqual(changed.records[1].raw,b"ABC\0")
        self.assertEqual(changed.records[1].padding,b"\0"*4)
        self.assertEqual(changed.records[2].raw,b"Y\0")
        self.assertEqual(changed.command_blocks,original.command_blocks)
        self.assertEqual([r.metadata for r in changed.records],[r.metadata for r in original.records])

    def test_old_ceil_dialogue_padding_detected(self):
        data=event(b"ABC\0")
        # Missing extra word causes the command stream to be read as metadata.
        broken=data[:32]+data[36:]
        with self.assertRaises(at.FormatError):
            at.parse_evd(broken)

    def test_length_edit_preserves_vm_commands_headers_and_choices(self):
        original=at.parse_evd(event())
        changed=at.rebuild_evd(original,{"dialogue/0":"テスト".encode("cp932")+b"\0"})
        parsed=at.parse_evd(changed)
        self.assertEqual(parsed.command_blocks,original.command_blocks)
        self.assertEqual(parsed.records[0].metadata,original.records[0].metadata)
        self.assertEqual(parsed.records[1].raw,original.records[1].raw)
        self.assertEqual(parsed.records[0].text,"テスト")

    def test_choice_edit_preserves_dialogue(self):
        original=at.parse_evd(event())
        changed=at.parse_evd(at.rebuild_evd(original,{"choice/0/0":b"ABCD\0"}))
        self.assertEqual(changed.records[0].raw,original.records[0].raw)
        self.assertEqual(changed.records[0].padding,original.records[0].padding)
        self.assertEqual(changed.records[1].text,"ABCD")

    def test_reject_truncation_bad_cp932_and_trailing_garbage(self):
        data=event()
        for corrupt in [b"",data[:-1],data+b"garbage",event(b"\x82\0"),event(b"A\0B\0")]:
            with self.subTest(length=len(corrupt)), self.assertRaises(at.FormatError):
                at.parse_evd(corrupt)

    def test_reject_unknown_record_or_missing_terminator(self):
        parsed=at.parse_evd(event())
        for replacements in [{"unknown":b"A\0"},{"dialogue/0":b"A"}]:
            with self.assertRaises(at.FormatError):
                at.rebuild_evd(parsed,replacements)


class OverlayTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root=Path(self.temp.name)/"source"
        root.mkdir()
        synthetic_root(root)
        self.source=at.Source(root)
        self.catalog=self.source.catalog()
        self.row=self.catalog["records"][0]
        self.overlay={"format":at.OVERLAY_FORMAT,"binding":dict(self.catalog["binding"]),
                      "targets":{self.row["id"]:{"source_sha256":self.row["source_sha256"],
                      "segments":[{"kind":"text","text":"Привет, мир! Ёж."}]}}}

    def test_native_cyrillic_allowed_but_binary_font_gap_rejected(self):
        compiled=at.compile_overlay(self.catalog,self.overlay)
        self.assertFalse(compiled["font_verified"])
        self.assertIn("Привет",compiled["targets"][self.row["id"]]["segments"][0]["text"])
        with self.assertRaises(at.FormatError):
            at.binary_targets(self.catalog,compiled)

    def test_build_resource_or_source_drift_rejected(self):
        for field in ["elf_sha256","rpk_sha256","index_sha256","serial"]:
            bad=copy.deepcopy(self.overlay);bad["binding"][field]="changed"
            with self.subTest(field=field),self.assertRaises(at.FormatError):
                at.compile_overlay(self.catalog,bad)
        bad=copy.deepcopy(self.overlay)
        bad["targets"][self.row["id"]]["source_sha256"]="00"*32
        with self.assertRaises(at.FormatError):
            at.compile_overlay(self.catalog,bad)

    def test_unknown_id_rejected(self):
        bad=copy.deepcopy(self.overlay);bad["targets"]["Event/unknown.evd:dialogue/0"]={}
        with self.assertRaises(at.FormatError):
            at.compile_overlay(self.catalog,bad)

    def test_ascii_trail_bytes_not_tokens_and_nfkc_not_source(self):
        text="Ａ　Ｂ" # cp932 8260 8140 8261 includes ASCII-valued trail bytes.
        self.assertEqual(at.text_segments(text),[{"kind":"text","text":text}])
        self.assertEqual(self.row["display_nfkc"],"A")
        self.assertNotEqual(self.row["source_text"],self.row["display_nfkc"])

    def test_protected_unknown_and_hymmnos_runs_exact_order_multiplicity(self):
        source=at.text_segments("ＡCRＢ#0hymn##ＣIM03ＤVB15CS30")
        target=copy.deepcopy(source);target[0]["text"]="Привет"
        self.assertEqual(at.validate_segments(source,target),target)
        for mutate in [lambda t:t.pop(1),lambda t:t.append({"kind":"opaque_ascii","hex":"4352"}),
                       lambda t:t[1].update(hex="494d3030"),lambda t:t.reverse()]:
            bad=copy.deepcopy(target);mutate(bad)
            with self.assertRaises(at.FormatError):
                at.validate_segments(source,bad)

    def test_noop_overlay_binary_exact(self):
        self.overlay["targets"][self.row["id"]]["segments"]=self.row["segments"]
        compiled=at.compile_overlay(self.catalog,self.overlay)
        values=at.binary_targets(self.catalog,compiled)
        parsed=next(self.source.events())[1]
        self.assertEqual(at.rebuild_evd(parsed,values[self.row["resource"]]),parsed.raw)

    def test_reject_unknown_segment_schema_and_raw_controls(self):
        for bad in [[{"kind":"tag","text":"CR"}], [{"kind":"text","text":"bad\ntext"}],
                    [{"kind":"text","text":"\ud800"}], [{"kind":"opaque_ascii","hex":"00"}]]:
            with self.assertRaises(at.FormatError):
                at.validate_segments([],bad)

    def test_duplicate_json_key_rejected(self):
        path=Path(self.temp.name)/"duplicate.json";path.write_text('{"a":1,"a":2}')
        with self.assertRaises(at.FormatError):
            at.load_json(path)

    def test_extract_exact_bytes_and_refuse_overwrite(self):
        out=Path(self.temp.name)/"extract"
        self.assertEqual(at.extract_entries(self.source,out),2)
        first=self.source.entries[0]
        self.assertEqual((out/first.name).read_bytes(),self.source.read(first))
        with self.assertRaises(FileExistsError):
            at.extract_entries(self.source,out)

    def test_output_inside_source_or_project_refused(self):
        for path in [self.source.root/"new.json",TOOL.parent/"game-data.json"]:
            with self.assertRaises(at.FormatError):
                at.new_output(path,self.source.root)

    def test_cross_build_comparison_is_candidate_only_and_hash_bound(self):
        result=at.compare_catalogs(self.catalog,self.catalog)
        self.assertEqual(result["counts"]["identical_command_resources"],2)
        self.assertEqual(len(result["candidates"]),len(self.catalog["records"]))
        self.assertFalse(result["unresolved_left"])
        self.assertEqual(result["status"],"candidates-not-semantic-approval")
        self.assertEqual(result["left_binding"],self.catalog["binding"])

    def test_cross_build_insertions_use_unique_headers_not_row_offsets(self):
        right=copy.deepcopy(self.catalog)
        inserted=copy.deepcopy(right["records"][0])
        inserted["header_words"][3]=88
        original=right["records"][0]
        original["id"]="Event/1.evd:dialogue/1";original["record"]="dialogue/1"
        right["records"].insert(0,inserted)
        result=at.compare_catalogs(self.catalog,right)
        candidate=next(c for c in result["candidates"] if c["left_id"]==self.row["id"])
        self.assertEqual(candidate["right_id"],"Event/1.evd:dialogue/1")
        self.assertEqual(candidate["method"],"unique_header_both_sides")
        self.assertIn(inserted["id"],result["unpaired_right_ids"])

    def test_cross_build_ambiguous_headers_and_changed_vm_remain_unresolved(self):
        right=copy.deepcopy(self.catalog)
        duplicate=copy.deepcopy(right["records"][0]);duplicate["id"]+="-duplicate"
        right["records"].insert(0,duplicate)
        result=at.compare_catalogs(self.catalog,right)
        self.assertIn(self.row["id"],[r["left_id"] for r in result["unresolved_left"]])
        right=copy.deepcopy(self.catalog)
        right["resources"][0]["command_sha256"][0]="different"
        result=at.compare_catalogs(self.catalog,right)
        self.assertTrue(any(r["reason"]=="command_stream_changed" for r in result["unresolved_left"]))

    def test_public_cli_roundtrip_and_failure_exit(self):
        out=Path(self.temp.name)/"receipt.json"
        result=subprocess.run([sys.executable,"-B",str(TOOL),"roundtrip","--root",str(self.source.root),"--out",str(out)],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        receipt=json.loads(out.read_text())
        self.assertTrue(receipt["all_byte_identical"])
        self.assertEqual(receipt["evd_files"],2)
        again=subprocess.run([sys.executable,"-B",str(TOOL),"roundtrip","--root",str(self.source.root),"--out",str(out)],capture_output=True,text=True)
        self.assertEqual(again.returncode,2)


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
