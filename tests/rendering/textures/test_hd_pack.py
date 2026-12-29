"""Synthetic DDS/name/intake contracts plus compile/run of the project C++ adapter."""
import copy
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
CORE = Path(os.environ.get("PS2_RUNTIME_ROOT", ROOT/"upstream/runtime/core"))
TOOL = ROOT / "tools/index_hd_pack.py"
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



def raw_dds(width=7, height=5, mips=3, *, bgra=False, dx10=False):
    """Independent byte fixture with intermediate alpha and nonzero hidden RGB."""
    header = bytearray(128)
    header[:4] = b"DDS "
    struct.pack_into("<7I", header, 4, 124, 6 | 8 | (0x20000 if mips else 0),
                     height, width, width * 4, 0, mips)
    if dx10:
        struct.pack_into("<2I4s", header, 76, 32, 5, b"DX10")
        header += struct.pack("<5I", 87 if bgra else 28, 3, 0, 1, 0)
    else:
        red, blue = (0xff0000, 0xff) if bgra else (0xff, 0xff0000)
        struct.pack_into("<8I", header, 76, 32, 0x41, 0, 32, red, 0xff00, blue, 0xff000000)
    n = sum(max(1, width >> i) * max(1, height >> i) for i in range(max(1, mips)))
    rgba = bytes(v for i in range(n) for v in (i*37%256, (255-i)%256, i*13%256, (0,1,63,127,128,255)[i%6]))
    payload = (bytes(v for i in range(0, len(rgba), 4) for v in
                     (rgba[i+2], rgba[i+1], rgba[i], rgba[i+3])) if bgra else rgba)
    return bytes(header) + payload, rgba[:width*height*4]


def cli(*args):
    return subprocess.run([sys.executable, TOOL, *args], capture_output=True, text=True, timeout=30)


def index_pack(root, elf, serial='SLPS-25604'):
    with tempfile.TemporaryDirectory() as folder:
        target = Path(folder) / 'index.json'
        result = cli('index', root, '--source-elf', elf, '--source-serial', serial,
                     '--pack-serial', 'SLUS-21445', '--out', target)
        if result.returncode:
            assert not target.exists()
            raise ValueError(result.stderr)
        return json.loads(target.read_bytes())


def verify(index, root, elf):
    with tempfile.TemporaryDirectory() as folder:
        manifest = Path(folder) / 'index.json'
        manifest.write_text(json.dumps(index))
        result = cli('verify', manifest, '--pack-root', root, '--source-elf', elf)
        if result.returncode:
            raise ValueError(result.stderr)
        return json.loads(result.stdout)['summary']


def indexed_entry(filename, payload):
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        elf = root / 'game.elf'
        elf.write_bytes(b'\x7fELF\x01\x01synthetic fixture')
        pack = root / 'pack'
        pack.mkdir()
        (pack / filename).write_bytes(payload)
        return index_pack(pack, elf)['entries'][0]


def texture_key(filename):
    return indexed_entry(filename, dds())['key']


def metadata(payload):
    return indexed_entry(BASIC, payload)['dds']


class NameTests(unittest.TestCase):
    def test_short_hashes_and_old_tcc_normalization(self):
        key = texture_key(BASIC)
        self.assertEqual(key["lookup_name"], "100dbaf6fe5b6618-8c4e4357aef7cb3-0000221b")
        self.assertEqual((key["psm"], key["source_width"], key["source_height"]), (0x1B, 256, 256))
        self.assertEqual(texture_key("1-2-00006213.dds")["tex0_hash"], "1")

    def test_legacy_region_retains_origin_and_full_axis_fallback(self):
        key = texture_key(REGION)
        self.assertEqual(key["legacy_region_bounds"], [0, 0, 80, 128])
        self.assertEqual((key["region_width"], key["region_height"]), (0, 48))
        self.assertEqual((key["source_width"], key["source_height"]), (128, 48))
        self.assertEqual(key["lookup_name"], "3c700cb3e68cdcb8-752df612a47e3473-r0x48-00001de4")
        self.assertEqual(texture_key("1-2-r0x48-00005de4.dds")["region_height"], 48)
        self.assertEqual(texture_key("1-2-R0X48-00005DE4.DDS")["region_height"], 48)

    def test_direct_color_no_clut_and_texa_bits(self):
        key = texture_key("a-ff808a01.dds")
        self.assertEqual((key["psm"], key["ta0"], key["aem"], key["ta1"]), (1, 1, 1, 255))
        self.assertEqual(key["clut_hash"], "0")

    def test_invalid_names_and_palette_contract(self):
        for name in ["g-2-00006213.dds", "1-2-3-00006213.dds",
                     "1-00006213.dds", "1-2-00002200.dds", "1-2-00006213-mip1.dds",
                     "1-2-r0000000000000000-00006213.dds", "1-00000003.dds"]:
            with self.subTest(name=name), self.assertRaises(ValueError):
                texture_key(name)


class DdsTests(unittest.TestCase):
    def test_observed_bc3_and_exact_extents(self):
        data = dds(512, 192)
        meta = metadata(data)
        self.assertEqual(meta["color_format"], "BC3_UNORM")
        self.assertEqual(meta["color_space"], "unspecified_legacy")
        self.assertEqual(meta["mip_count_field"], 0)
        self.assertEqual(meta["mips"], [{"level": 0, "width": 512, "height": 192,
                                        "offset": 128, "size": 98304, "row_bytes": 2048}])

    def test_keep_mips_odd_sizes_and_bc1(self):
        data = dds(7, 5, fourcc=b"DXT1", mips=3)
        meta = metadata(data)
        self.assertEqual([m["size"] for m in meta["mips"]], [32, 8, 8])
        self.assertEqual([m["offset"] for m in meta["mips"]], [128, 160, 168])

    def test_dx10_srgb_alpha_and_full_resolution(self):
        data = dds(3840, 2160, fourcc=b"DX10", dxgi=78)
        meta = metadata(data)
        self.assertEqual((meta["color_format"], meta["color_space"], meta["alpha_mode"]),
                         ("BC3_UNORM_SRGB", "explicit_srgb", 1))
        self.assertEqual(meta["mips"][0]["offset"], 148)
        self.assertEqual((meta["width"], meta["height"]), (3840, 2160))


    @unittest.skipUnless(shutil.which("c++"), "C++ compiler not installed")
    def test_raw_native_parser_and_pixels(self):
        # The production codec independently checks headers and decodes pixel
        # words, including RGB hidden under alpha zero and raw GS opacity 128.
        cpp = r"""
#include "at1_dds.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<std::uint8_t> b{std::istreambuf_iterator<char>(in), {}};
    try {
        const auto l = at1::dds::inspect(b,b.size());
        std::vector<std::uint32_t> words(l.bytes / 4);
        for (std::size_t i = 0;i < words.size();++i)
            words[i] = at1::dds::detail::u32(b,l.offset+i*4);
        at1::dds::View view{l.width,l.height,l.format,words};
        for (unsigned y=0;y<l.height;++y)
            for (unsigned x=0;x<l.width;++x) {
                auto p=at1::dds::decode_texel(view,x,y);
                for (unsigned c=0;c<4;++c) std::cout.put(char(p>>(8*c)));
            }
    } catch (const std::runtime_error &) { return 1; }
}
"""
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            source, exe, fixture = path/"raw.cpp", path/"raw", path/"raw.dds"
            source.write_text(cpp)
            built = subprocess.run([shutil.which("c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
                                    "-I", CORE/"runtime/src/render/gpu", "-I", CORE/"runtime/include", source, "-o", exe],
                                   capture_output=True, text=True, timeout=60)
            self.assertEqual(built.returncode, 0, built.stderr)
            for bgra in (False, True):
                for dx10 in (False, True):
                    good, pixels = raw_dds(bgra=bgra, dx10=dx10)
                    meta = metadata(good)
                    self.assertEqual(meta["color_format"], "BGRA8_UNORM" if bgra else "RGBA8_UNORM")
                    self.assertEqual([m["size"] for m in meta["mips"]], [140,24,4])
                    self.assertEqual([m["row_bytes"] for m in meta["mips"]], [28,12,4])
                    fixture.write_bytes(good)
                    result = subprocess.run([exe, fixture], capture_output=True, timeout=10)
                    self.assertEqual((result.returncode, result.stdout), (0,pixels))
                    fields = [(20, 32), (8,6), (8,0x8000e), (8,0x80000e),
                              (16,8193), (28,4), (112,0x200), (24,2)]
                    fields += [(128,29),(128,90),(144,2),(144,3),(144,4),(136,1),(140,2),(132,4)] if dx10 else [(104,0),(96,0),(80,0x40),(88,24)]
                    variants = [good[:-1], good+b"x"]
                    for offset, value in fields:
                        bad = bytearray(good)
                        struct.pack_into("<I",bad,offset,value)
                        variants.append(bytes(bad))
                    for bad in variants:
                        with self.assertRaises(ValueError):
                            metadata(bad)
                        fixture.write_bytes(bad)
                        self.assertEqual(subprocess.run([exe,fixture], capture_output=True,timeout=10).returncode,1)

    def test_compressed_archival_index_retains_bc7(self):
        self.assertEqual(metadata(dds(fourcc=b"DX10",dxgi=98))["color_format"], "BC7_UNORM")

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
            with self.subTest(header=data[:32]), self.assertRaises(ValueError):
                metadata(data)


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
        return index_pack(self.pack, self.elf)

    def test_bound_deterministic_readonly_index_and_region_warning(self):
        original = self.texture.read_bytes()
        first = self.index()
        self.assertEqual(first, self.index())
        self.assertTrue(first["serial_mismatch"])
        self.assertEqual(first["compatibility"], "unverified_no_native_texture_matches_recorded")
        self.assertEqual(first["summary"]["files"], 1)
        self.assertEqual(verify(first, self.pack, self.elf), first["summary"])
        self.assertEqual(self.texture.read_bytes(), original)
        self.assertEqual(list(self.pack.iterdir()), [self.texture])

    def test_reject_same_length_payload_and_elf_drift(self):
        index = self.index()
        payload = bytearray(self.texture.read_bytes())
        payload[-1] ^= 1
        self.texture.write_bytes(payload)
        with self.assertRaises(ValueError):
            verify(index, self.pack, self.elf)
        self.texture.write_bytes(dds())
        self.elf.write_bytes(self.elf.read_bytes()+b"changed")
        with self.assertRaises(ValueError):
            verify(index, self.pack, self.elf)

    def test_reject_inventory_manifest_drift_and_colliding_keys(self):
        index = self.index()
        broken = copy.deepcopy(index)
        broken["entries"][0]["dds"]["width"] = 999
        with self.assertRaises(ValueError):
            verify(broken, self.pack, self.elf)
        extra = self.pack / "1-2-00006213.dds"
        extra.write_bytes(dds())
        with self.assertRaises(ValueError):
            verify(index, self.pack, self.elf)
        extra.unlink()
        (self.pack / BASIC.replace("0000621b", "0000221b")).write_bytes(dds())
        with self.assertRaises(ValueError):
            self.index()

    def test_reject_symlinks_empty_pack_junk_and_bad_serial(self):
        with self.assertRaises(ValueError):
            index_pack(self.pack, self.elf, "SLPS_256.04")
        (self.pack / "link.dds").symlink_to(self.texture)
        with self.assertRaises(ValueError):
            self.index()
        (self.pack / "link.dds").unlink()
        self.texture.unlink()
        with self.assertRaises(ValueError):
            self.index()
        (self.pack / "readme.txt").write_text("not an intake texture")
        with self.assertRaises(ValueError):
            self.index()

    def test_cli_create_verify_refuse_pack_write_and_overwrite(self):
        out = self.root / "private-index.json"
        options = ["--source-elf", self.elf, "--source-serial", "SLPS-25604", "--pack-serial", "SLUS-21445"]
        create = cli("index", self.pack, *options, "--out", out)
        self.assertEqual(create.returncode, 0, create.stderr)
        verify = cli("verify", out, "--pack-root", self.pack, "--source-elf", self.elf)
        self.assertEqual(verify.returncode, 0, verify.stderr)
        self.assertTrue(json.loads(verify.stdout)["verified"])
        self.assertEqual(cli("index", self.pack, *options, "--out", out).returncode, 1)
        inside = self.pack / "index.json"
        self.assertEqual(cli("index", self.pack, *options, "--out", inside).returncode, 1)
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
                                      "-I", CORE/"runtime/src/render/gpu", "-I", CORE/"runtime/include",
                                      src, "-o", exe], capture_output=True, text=True)
            self.assertEqual(compile.returncode, 0, compile.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(run.stdout.splitlines(), [texture_key(BASIC)["lookup_name"],
                             texture_key(REGION)["lookup_name"], "a-ff808a01", "a-00002200"])


if __name__ == "__main__":
    unittest.main()
