"""Synthetic DDS/name/intake contracts plus compile/run of the project C++ adapter."""
import copy
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/index_hd_pack.py"
spec = importlib.util.spec_from_file_location("index_hd_pack", TOOL)
hd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hd)
BASIC = "100dbaf6fe5b6618-8c4e4357aef7cb3-0000621b.dds"
REGION = "3c700cb3e68cdcb8-752df612a47e3473-r80005000000000-00005de4.dds"


def dds(width=8, height=8, fourcc=b"DXT5", mips=0, dxgi=77):
    header = bytearray(128)
    header[:4] = b"DDS "
    levels = max(1, mips)
    block = 8 if fourcc == b"DXT1" or (fourcc == b"DX10" and dxgi in (71, 72)) else 16
    sizes = [max(1, (max(1, width >> i)+3)//4) * max(1, (max(1, height >> i)+3)//4) * block
             for i in range(levels)]
    struct.pack_into("<7I", header, 4, 124, 0x81007 | (0x20000 if mips else 0),
                     height, width, sizes[0], 0, mips)
    struct.pack_into("<2I4s", header, 76, 32, 4, fourcc)
    struct.pack_into("<I", header, 108, 0x1000 | (0x400008 if levels > 1 else 0))
    if fourcc == b"DX10":
        header += struct.pack("<5I", dxgi, 3, 0, 1, 1)
    return bytes(header) + b"\x12" * sum(sizes)


class NameTests(unittest.TestCase):
    def test_short_hashes_and_old_tcc_normalization(self):
        key = hd.parse_name(BASIC)
        self.assertEqual(key["lookup_name"], "100dbaf6fe5b6618-8c4e4357aef7cb3-0000221b")
        self.assertEqual((key["psm"], key["source_width"], key["source_height"]), (0x1B, 256, 256))
        self.assertEqual(hd.parse_name("1-2-00006213.dds")["tex0_hash"], "1")

    def test_legacy_region_retains_origin_and_full_axis_fallback(self):
        key = hd.parse_name(REGION)
        self.assertEqual(key["legacy_region_bounds"], [0, 0, 80, 128])
        self.assertEqual((key["region_width"], key["region_height"]), (0, 48))
        self.assertEqual((key["source_width"], key["source_height"]), (128, 48))
        self.assertEqual(key["lookup_name"], "3c700cb3e68cdcb8-752df612a47e3473-r0x48-00001de4")
        self.assertEqual(hd.parse_name("1-2-r0x48-00005de4.dds")["region_height"], 48)
        self.assertEqual(hd.parse_name("1-2-R0X48-00005DE4.DDS")["region_height"], 48)

    def test_direct_color_no_clut_and_texa_bits(self):
        key = hd.parse_name("a-ff808a01.dds")
        self.assertEqual((key["psm"], key["ta0"], key["aem"], key["ta1"]), (1, 1, 1, 255))
        self.assertEqual(key["clut_hash"], "0")

    def test_invalid_names_and_palette_contract(self):
        for name in ["../"+BASIC, "g-2-00006213.dds", "1-2-3-00006213.dds",
                     "1-00006213.dds", "1-2-00002200.dds", "1-2-00006213-mip1.dds",
                     "1-2-r0000000000000000-00006213.dds", "1-00000003.dds"]:
            with self.subTest(name=name), self.assertRaises(hd.FormatError):
                hd.parse_name(name)


class DdsTests(unittest.TestCase):
    def test_observed_bc3_and_exact_extents(self):
        data = dds(512, 192)
        meta = hd.read_dds(data[:148], len(data))
        self.assertEqual(meta["color_format"], "BC3_UNORM")
        self.assertEqual(meta["color_space"], "unspecified_legacy")
        self.assertEqual(meta["mip_count_field"], 0)
        self.assertEqual(meta["mips"], [{"level": 0, "width": 512, "height": 192,
                                        "offset": 128, "size": 98304, "row_bytes": 2048}])

    def test_keep_mips_odd_sizes_and_bc1(self):
        data = dds(7, 5, fourcc=b"DXT1", mips=3)
        meta = hd.read_dds(data[:148], len(data))
        self.assertEqual([m["size"] for m in meta["mips"]], [32, 8, 8])
        self.assertEqual([m["offset"] for m in meta["mips"]], [128, 160, 168])

    def test_dx10_srgb_alpha_and_full_resolution(self):
        data = dds(3840, 2160, fourcc=b"DX10", dxgi=78)
        meta = hd.read_dds(data[:148], len(data))
        self.assertEqual((meta["color_format"], meta["color_space"], meta["alpha_mode"]),
                         ("BC3_UNORM_SRGB", "explicit_srgb", 1))
        self.assertEqual(meta["mips"][0]["offset"], 148)
        self.assertEqual((meta["width"], meta["height"]), (3840, 2160))

    def test_reject_corrupt_headers_payloads_volumes_and_arrays(self):
        good = dds()
        cases = [b"no DDS", good[:-1], good+b"junk"]
        for offset, value in [(4, 123), (8, 0), (12, 0), (24, 2), (28, 99),
                              (76, 31), (80, 0), (112, 0x200)]:
            bad = bytearray(good)
            struct.pack_into("<I", bad, offset, value)
            cases.append(bytes(bad))
        bad = bytearray(dds(fourcc=b"DX10"))
        struct.pack_into("<I", bad, 140, 2)
        cases.append(bytes(bad))
        for data in cases:
            with self.subTest(header=data[:32]), self.assertRaises(hd.FormatError):
                hd.read_dds(data[:148], len(data))


class IntakeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.pack = self.root / "pack"
        self.pack.mkdir()
        self.texture = self.pack / BASIC
        self.texture.write_bytes(dds())
        self.elf = self.root / "SLPS_256.04"
        self.elf.write_bytes(b"\x7fELF\x01\x01"+b"synthetic test fixture")

    def index(self):
        return hd.build_index(self.pack, self.elf, "SLPS-25604", "SLUS-21445")

    def test_bound_deterministic_readonly_index_and_region_warning(self):
        original = self.texture.read_bytes()
        first = self.index()
        self.assertEqual(first, self.index())
        self.assertTrue(first["serial_mismatch"])
        self.assertEqual(first["compatibility"], "unverified_no_native_texture_matches_recorded")
        self.assertEqual(first["summary"]["files"], 1)
        self.assertEqual(hd.verify_index(first, self.pack, self.elf), first["summary"])
        self.assertEqual(self.texture.read_bytes(), original)
        self.assertEqual(list(self.pack.iterdir()), [self.texture])

    def test_reject_same_length_payload_and_elf_drift(self):
        index = self.index()
        payload = bytearray(self.texture.read_bytes())
        payload[-1] ^= 1
        self.texture.write_bytes(payload)
        with self.assertRaises(hd.FormatError):
            hd.verify_index(index, self.pack, self.elf)
        self.texture.write_bytes(dds())
        self.elf.write_bytes(self.elf.read_bytes()+b"changed")
        with self.assertRaises(hd.FormatError):
            hd.verify_index(index, self.pack, self.elf)

    def test_reject_inventory_manifest_drift_and_colliding_keys(self):
        index = self.index()
        broken = copy.deepcopy(index)
        broken["entries"][0]["dds"]["width"] = 999
        with self.assertRaises(hd.FormatError):
            hd.verify_index(broken, self.pack, self.elf)
        extra = self.pack / "1-2-00006213.dds"
        extra.write_bytes(dds())
        with self.assertRaises(hd.FormatError):
            hd.verify_index(index, self.pack, self.elf)
        extra.unlink()
        (self.pack / BASIC.replace("0000621b", "0000221b")).write_bytes(dds())
        with self.assertRaises(hd.FormatError):
            self.index()

    def test_reject_symlinks_empty_pack_junk_and_bad_serial(self):
        with self.assertRaises(hd.FormatError):
            hd.build_index(self.pack, self.elf, "SLPS_256.04", "SLUS-21445")
        (self.pack / "link.dds").symlink_to(self.texture)
        with self.assertRaises(hd.FormatError):
            self.index()
        (self.pack / "link.dds").unlink()
        self.texture.unlink()
        with self.assertRaises(hd.FormatError):
            self.index()
        (self.pack / "readme.txt").write_text("not an intake texture")
        with self.assertRaises(hd.FormatError):
            self.index()

    def cli(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True)

    def test_cli_create_verify_refuse_pack_write_and_overwrite(self):
        out = self.root / "private-index.json"
        options = ["--source-elf", self.elf, "--source-serial", "SLPS-25604", "--pack-serial", "SLUS-21445"]
        create = self.cli("index", self.pack, *options, "--out", out)
        self.assertEqual(create.returncode, 0, create.stderr)
        verify = self.cli("verify", out, "--pack-root", self.pack, "--source-elf", self.elf)
        self.assertEqual(verify.returncode, 0, verify.stderr)
        self.assertTrue(json.loads(verify.stdout)["verified"])
        self.assertEqual(self.cli("index", self.pack, *options, "--out", out).returncode, 1)
        inside = self.pack / "index.json"
        self.assertEqual(self.cli("index", self.pack, *options, "--out", inside).returncode, 1)
        self.assertFalse(inside.exists())


class NativeKeyAdapterTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("c++"), "C++ compiler not installed")
    def test_compile_run_current_key_normalization_and_texa_contract(self):
        source = r'''
#include "pcsx2_replacement_key.hpp"
#include <iostream>
int main() {
    using artonelico::hd::ReplacementKey;
    auto t = [](unsigned psm, unsigned tw, unsigned th) {
        return (std::uint64_t(psm)<<20) | (std::uint64_t(tw)<<26) |
               (std::uint64_t(th)<<30) | (1ull<<34) | 123;
    };
    std::cout << ReplacementKey::from_compatible_hashes(0x100dbaf6fe5b6618ull,
        0x8c4e4357aef7cb3ull, t(0x1b,8,8), ~0ull).lookup_name() << '\n';
    std::cout << ReplacementKey::from_compatible_hashes(0x3c700cb3e68cdcb8ull,
        0x752df612a47e3473ull, t(0x24,7,7), ~0ull, 0,48).lookup_name() << '\n';
    std::cout << ReplacementKey::from_compatible_hashes(10,11,t(1,8,2),
        1ull | (1ull<<15) | (255ull<<32)).lookup_name() << '\n';
    std::cout << ReplacementKey::from_compatible_hashes(10,11,t(0,8,8),~0ull).lookup_name() << '\n';
    try { ReplacementKey::from_compatible_hashes(1,2,t(3,1,1),0); return 7; }
    catch (const std::invalid_argument&) {}
}
'''
        with tempfile.TemporaryDirectory() as temp:
            src, exe = Path(temp)/"test.cpp", Path(temp)/"key-test"
            src.write_text(source)
            compile = subprocess.run([shutil.which("c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                                      "-I", str(ROOT/"upstream/runtime/runtime/src/render/gpu"), str(src), "-o", str(exe)], capture_output=True, text=True)
            self.assertEqual(compile.returncode, 0, compile.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(run.stdout.splitlines(), [hd.parse_name(BASIC)["lookup_name"],
                             hd.parse_name(REGION)["lookup_name"], "a-ff808a01", "a-00002200"])


if __name__ == "__main__":
    unittest.main()
