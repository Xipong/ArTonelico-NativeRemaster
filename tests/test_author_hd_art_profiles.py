"""Synthetic-only checks for per-art authoring; no retail files required."""
import json
import contextlib
import io
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import subprocess
import unittest
from unittest.mock import patch

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import author_hd_art as art


class Profiles(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def regions(self, rows):
        path = self.root / "regions.json"
        path.write_text(json.dumps(rows))
        return path

    def image(self):
        image = Image.new("RGBA", (8, 4), (255, 0, 0, 128))
        image.paste((0, 0, 255, 0), (4, 0, 8, 4))
        image.putpixel((2, 2), (0, 255, 0, 64))
        return image

    @unittest.skipUnless(shutil.which("clang++"), "native texture witness needs clang++")
    def test_indexed_full_upload_with_unassigned_header_pitch(self):
        # Same 256x256 source at two legal TIM2 header bindings. Each 128x64
        # page differs, so hashing a one-page stride would alias real texels.
        w = h = 256
        packed = bytes((41 * (x // 128) + 17 * (y // 64) + x * y) & 255
                       for y in range(h) for x in range(w))
        palette = bytes(v for i in range(256) for v in (i, 255-i, (i*7)&255, 128))
        catalog_dir = self.root / "catalog"
        catalog_dir.mkdir()
        catalog = catalog_dir / "catalog.json"
        entries = []
        for stride in (0, 4):
            header = bytearray(64)
            header[:5] = b"TIM2\x04"
            struct.pack_into('<H', header, 6, 1)
            tex0 = (stride << 14) | (0x13 << 20) | (8 << 26) | (8 << 30)
            struct.pack_into('<3I2H4B2HQ', header, 16, 48+len(packed)+len(palette), len(palette), len(packed),
                             48, 256, 0, 1, 3, 5, w, h, tex0)
            material = bytes(header) + packed + palette
            name = f"source-{stride}.tm2"
            (catalog_dir / name).write_bytes(material)
            entries.append(dict(id=f"pitch{stride}", member_name=name, status="decoded",
                                source_tm2=name, decoded_sha256=art.sha(material)))
        catalog.write_text(json.dumps(dict(format="at1-texture-source-inventory-v1",
                                           elf_sha256=art.ELF_SHA256, entries=entries)))
        keys = []
        for entry in entries:
            with contextlib.redirect_stdout(io.StringIO()):
                target = self.root / (entry['id'] + '.json')
                self.assertEqual(art.main(["witness", "--catalog", str(catalog), "--asset", entry['id'],
                                           "--output", str(target)]), 0)
            row, = json.loads(target.read_text())['rows']
            keys.append(row['key'])
            self.assertEqual(row['source_sha256'], entry['decoded_sha256'])
            self.assertFalse(row['actual_game_draw_observed'])
        self.assertEqual(keys[0], keys[1])

    def test_witness_native_probe_receives_exact_admitted_source(self):
        # The real native key calculation has its own integration proof above.
        # This test controls the file-reopen race at the subprocess boundary.
        original = self.root/'source.tm2'
        data = bytearray(80);data[:5]=b"TIM2\x04";data=bytes(data)
        original.write_bytes(data)
        row={'id':'fixture','decoded_sha256':art.sha(data)}
        target=self.root.parent/(self.root.name+'-witness.json')
        self.addCleanup(target.unlink,missing_ok=True)
        args=type('Args',(),dict(catalog=None,asset='fixture',output=target,cxx='unused',vulkan_include=self.root))()
        observed=[]
        def subprocess_boundary(command, **kwargs):
            if not kwargs.get('capture_output'):
                original.write_bytes(b'changed after admission')
                return subprocess.CompletedProcess(command,0)
            observed.append(Path(command[1]).read_bytes())
            return subprocess.CompletedProcess(command,0,'SOURCE_UPLOAD_KEY 123-000008c0 indexed_match=0 ','')
        with patch.object(art,'catalog_source',return_value=(row,original,data,None,self.root)), \
                patch.object(art,'decode_tm2',return_value=(None,{'tex0':'0'})), \
                patch.object(art.subprocess,'run',side_effect=subprocess_boundary):
            report=art.generate_witness(args)
        self.assertEqual(observed,[data])
        self.assertEqual(report['rows'][0]['source_sha256'],art.sha(data))
        self.assertEqual(original.read_bytes(),b'changed after admission')

    def test_end_to_end_dds_preserves_binary_raw_alpha(self):
        source = Image.new("RGBA", (8, 4), (255, 0, 0, 128))
        source.paste((0, 0, 255, 0), (4, 0, 8, 4))
        source_dir = self.root / "input"
        source_dir.mkdir()
        dds = source_dir / "123-000008c0.dds"
        dds.write_bytes(art.encode_bc3(source))
        output = self.root / "painted"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(art.main(["build", "--dds", str(dds), "--scale", "4", "--output", str(output)]), 0)
        receipt = json.loads((output / "art-receipt.json").read_text())
        self.assertEqual(receipt["profile"], "painted2d")
        fields = (output / receipt["style"]).read_text().split()
        self.assertEqual(fields[:5], ["AT1STYLE1", receipt["key"], "32", "16", "3"])
        self.assertEqual(fields[5], art.sha((output / receipt["dds"]).read_bytes()[128:]))
        self.assertEqual(fields[6], "painted2d")
        with Image.open(output / receipt["dds"]) as decoded:
            self.assertEqual(set(decoded.convert("RGBA").getchannel("A").tobytes()), {0, 128})
        self.assertEqual(dds.read_bytes(), art.encode_bc3(source))


    def test_lossless_authored_raw_master_and_mask(self):
        inputs = self.root / "input"
        inputs.mkdir()
        dds = inputs / "123-000008c0.dds"
        dds.write_bytes(art.encode_bc3(self.image()))
        master, mask = inputs/"master.png", inputs/"mask.png"
        rgb = Image.new("RGB",(16,8))
        rgb.putdata([(i*37%256, (255-i)%256, i*13%256) for i in range(128)])
        rgb.save(master)
        alpha = Image.new("L",rgb.size)
        alpha.putdata([(0,1,63,127,128,129,255)[i%7] for i in range(128)])
        alpha.save(mask)
        expected = rgb.copy()
        expected.putalpha(alpha)
        output = self.root/"raw"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(art.main(["build","--dds",str(dds),"--scale","2","--dds-format","rgba8",
                "--master",str(master),"--alpha-mask",str(mask),"--output",str(output)]),0)
        receipt=json.loads((output/"art-receipt.json").read_text())
        self.assertEqual(receipt["dds_format"],"RGBA8_UNORM")
        replacement=output/receipt["dds"]
        data=replacement.read_bytes()
        self.assertEqual(data[128:],expected.tobytes())
        with Image.open(replacement) as decoded:
            self.assertEqual(decoded.convert("RGBA").tobytes(),expected.tobytes())
        fields=(output/receipt["style"]).read_text().split()
        self.assertEqual(fields,["AT1STYLE1",receipt["key"],"16","8","4",
                                 art.sha(expected.tobytes()),"painted2d"])
        self.assertEqual(receipt["base_payload_sha256"],fields[5])
        self.assertEqual(receipt["dds_sha256"],art.sha(data))
        # Raw output can itself be exported as a source without losing hidden RGB.
        exported=self.root/"exported"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(art.main(["export","--dds",str(replacement),"--output",str(exported)]),0)
        with Image.open(exported/"source-rgb.png") as original:
            self.assertEqual(original.tobytes(),rgb.tobytes())
        with Image.open(exported/"source-alpha-raw.png") as original:
            self.assertEqual(original.tobytes(),alpha.tobytes())
        # Explicit BC3 and implicit default must retain the identical artifact.
        first, second = self.root/"first", self.root/"second"
        common=["build","--dds",str(dds),"--scale","2","--master",str(master),"--alpha-mask",str(mask)]
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(art.main(common+["--output",str(first)]),0)
            self.assertEqual(art.main(common+["--output",str(second),"--dds-format","bc3"]),0)
        for file in first.rglob("*"):
            if file.is_file():
                self.assertEqual(file.read_bytes(),(second/file.relative_to(first)).read_bytes())

    def test_raw_has_no_block_alignment_constraint(self):
        inputs = self.root / "input"
        inputs.mkdir()
        # A cropped key with 3x3 source dimensions, immutable raw source,
        # and a one-texel guard around the single artwork interior.
        dds = inputs / "123-r3x3-00000880.dds"
        source = Image.new("RGBA",(3,3),(17,19,23,128))
        source.putpixel((1,1),(3,7,11,0))
        dds.write_bytes(art.encode_rgba8(source))
        output = self.root/"raw"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(art.main(["build","--dds",str(dds),"--scale","1","--dds-format","rgba8",
                "--atlas-regions",str(self.regions([[0,0,3,3]])),"--output",str(output)]),0)
        receipt=json.loads((output/"art-receipt.json").read_text())
        self.assertEqual((output/receipt["dds"]).read_bytes()[128:],source.tobytes())

    def test_raw_submission_bound(self):
        # 8192-axis and 31 MiB rules are distinct; 4096x2048 fits BC3
        # but not raw (32 MiB), and refusal precedes output publication.
        inputs=self.root/"input"
        inputs.mkdir()
        dds=inputs/"123-000008c0.dds"
        dds.write_bytes(art.encode_bc3(self.image()))
        with contextlib.redirect_stderr(io.StringIO()):
            output=self.root/"oversized"
            self.assertEqual(art.main(["build","--dds",str(dds),"--scale","512","--dds-format","rgba8",
                                       "--output",str(output)]),1)
            self.assertFalse(output.exists())

    def test_bad_layout_does_not_publish_partial_pack(self):
        inputs = self.root / "input"
        inputs.mkdir()
        dds = inputs / "123-000008c0.dds"
        dds.write_bytes(art.encode_bc3(self.image()))
        output = self.root / "invalid"
        regions = self.regions([[1, 0, 3, 4]])
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(art.main(["build", "--dds", str(dds), "--scale", "2",
                "--atlas-regions", str(regions), "--output", str(output)]), 1)
        self.assertFalse(output.exists())


    def test_exported_atlas_keeps_cell_colors_and_artist_alpha(self):
        inputs = self.root / "input"
        inputs.mkdir()
        atlas = Image.new("RGBA", (8, 4), (255, 0, 0, 128))
        atlas.paste((0, 0, 255, 128), (4, 0, 8, 4))
        dds = inputs / "123-000008c0.dds"
        dds.write_bytes(art.encode_bc3(atlas))
        cells = self.regions([[0, 0, 4, 4], [4, 0, 4, 4]])
        mask = inputs / "mask.png"
        Image.new("L", (16, 8), 96).save(mask)
        for option in ("--smooth", "--pixel-edges"):
            output = self.root / option.lstrip("-")
            command = [sys.executable, art.__file__, "build", "--dds", str(dds),
                       "--scale", "2", "--atlas-regions", str(cells), option,
                       "--alpha-mask", str(mask), "--output", str(output)]
            result = subprocess.run(command, text=True, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            receipt = json.loads((output / "art-receipt.json").read_text())
            with Image.open(output / receipt["dds"]) as texture:
                rgba = texture.convert("RGBA")
                self.assertEqual(rgba.size, (16, 8))
                self.assertEqual(rgba.crop((0, 0, 8, 8)).tobytes(), bytes((255, 0, 0, 96)) * 64)
                self.assertEqual(rgba.crop((8, 0, 16, 8)).tobytes(), bytes((0, 0, 255, 96)) * 64)


if __name__ == "__main__":
    unittest.main()
