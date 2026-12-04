"""Synthetic-only checks for per-art authoring; no retail files required."""
import json
import contextlib
import io
from pathlib import Path
import shutil
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import author_hd_art as art


class Profiles(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def options(self, **changes):
        args = dict(master=None, nearest=False, alpha_mask=None, profile="painted2d",
                    smooth=False, atlas_regions=None)
        args.update(changes)
        return SimpleNamespace(**args)

    def regions(self, rows):
        path = self.root / "regions.json"
        path.write_text(json.dumps(rows))
        return path

    def image(self):
        image = Image.new("RGBA", (8, 4), (255, 0, 0, 128))
        image.paste((0, 0, 255, 0), (4, 0, 8, 4))
        image.putpixel((2, 2), (0, 255, 0, 64))
        return image

    def test_painted_default_preserves_palette_edges_and_raw_alpha(self):
        source = self.image()
        result, _, _ = art.render_master(source, (32, 16), self.options())
        self.assertEqual(result.tobytes(), source.resize((32, 16), Image.Resampling.NEAREST).tobytes())

    def test_smoothing_is_opt_in_and_alpha_is_unchanged(self):
        source = self.image()
        for options in (self.options(smooth=True), self.options(profile="model")):
            result, _, _ = art.render_master(source, (32, 16), options)
            nearest = source.resize((32, 16), Image.Resampling.NEAREST)
            self.assertNotEqual(result.convert("RGB").tobytes(), nearest.convert("RGB").tobytes())
            self.assertEqual(result.getchannel("A").tobytes(), source.getchannel("A").resize((32, 16), Image.Resampling.NEAREST).tobytes())

    def test_nearest_can_override_model(self):
        source = self.image()
        result, _, _ = art.render_master(source, (32, 16), self.options(profile="model", nearest=True))
        self.assertEqual(result.tobytes(), source.resize((32, 16), Image.Resampling.NEAREST).tobytes())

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

    def test_independent_cells_never_sample_neighbour_rgb(self):
        source = Image.new("RGBA", (8, 4), (255, 0, 0, 128))
        source.paste((0, 0, 255, 128), (4, 0, 8, 4))
        result, _, inputs = art.render_master(source, (32, 16), self.options(smooth=True,
            atlas_regions=self.regions([[0, 0, 4, 4], [4, 0, 4, 4]])))
        self.assertEqual(result.crop((0, 0, 16, 16)).tobytes(), bytes((255, 0, 0, 128)) * 256)
        self.assertEqual(result.crop((16, 0, 32, 16)).tobytes(), bytes((0, 0, 255, 128)) * 256)
        self.assertEqual(inputs["atlas_guard_source_pixels"], 1)

    def test_master_only_changes_interiors_not_gutters(self):
        source = self.image()
        master = self.root / "master.png"
        Image.new("RGB", (32, 16), "white").save(master)
        result, _, _ = art.render_master(source, (32, 16), self.options(master=master,
            atlas_regions=self.regions([[0, 0, 4, 4]])))
        nearest = source.resize((32, 16), Image.Resampling.NEAREST)
        self.assertEqual(result.getpixel((4, 4)), (255, 255, 255, 128))
        for point in [(0, 0), (15, 8), (20, 8)]:
            self.assertEqual(result.getpixel(point), nearest.getpixel(point))

    def test_bad_regions_fail_closed(self):
        for rows in ([], {}, [[True, 0, 4, 4]], [[0, 0, 2, 4]], [[-1, 0, 4, 4]],
                     [[0, 0, 9, 4]], [[0, 0, 4, 4], [2, 0, 4, 4]]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                art.atlas_regions(self.regions(rows), (8, 4))

    def test_compression_boundaries_cannot_cross_cells(self):
        with self.assertRaisesRegex(ValueError, "BC3 four-pixel"):
            art.render_master(self.image(), (16, 8), self.options(
                atlas_regions=self.regions([[1, 0, 3, 4]])))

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

    def test_explicit_alpha_edit_remains_opt_in(self):
        mask = self.root / "alpha.png"
        Image.new("L", (32, 16), 96).save(mask)
        result, _, inputs = art.render_master(self.image(), (32, 16), self.options(alpha_mask=mask))
        self.assertEqual(result.getchannel("A").getextrema(), (96, 96))
        self.assertIn("alpha_mask_sha256", inputs)

    def edge_fixture(self, alpha=128):
        source = Image.new("RGBA", (4, 4), (0, 0, 0, 128))
        source.putpixel((1, 0), (255, 255, 255, alpha))
        source.putpixel((0, 1), (255, 255, 255, alpha))
        return source

    def test_pixel_edges_reconstruct_corner_without_new_palette(self):
        source = self.edge_fixture()
        result, _, _ = art.render_master(source, (8, 8), self.options(pixel_edges=True))
        self.assertEqual(result.getpixel((2, 2)), (255, 255, 255, 128))
        self.assertEqual(result.getpixel((3, 3)), (0, 0, 0, 128))
        self.assertNotEqual(result.tobytes(), source.resize((8, 8), Image.Resampling.NEAREST).tobytes())
        palette = {source.getpixel((x, y)) for y in range(4) for x in range(4)}
        self.assertTrue(all(result.getpixel((x, y)) in palette for y in range(8) for x in range(8)))

    def test_pixel_edges_cannot_grow_alpha_silhouette(self):
        for alpha in (0, 64):
            source = self.edge_fixture(alpha)
            result = art.pixel_edges_2x(source)
            self.assertEqual(result.tobytes(), source.resize((8, 8), Image.Resampling.NEAREST).tobytes())

    def test_pixel_edge_rules_are_rotation_symmetric_and_compare_rgba(self):
        original = self.edge_fixture()
        reference = art.pixel_edges_2x(original)
        for rotation in (Image.Transpose.ROTATE_90, Image.Transpose.ROTATE_180, Image.Transpose.ROTATE_270):
            self.assertEqual(art.pixel_edges_2x(original.transpose(rotation)).tobytes(),
                             reference.transpose(rotation).tobytes())
        original.putpixel((1, 0), (255, 255, 255, 64))
        self.assertEqual(art.pixel_edges_2x(original).getpixel((2, 2)), (0, 0, 0, 128))

    def test_pixel_edges_preserve_boundary_and_nonmatching_gradient(self):
        source = self.edge_fixture()
        result = art.pixel_edges_2x(source)
        nearest = source.resize((8, 8), Image.Resampling.NEAREST)
        for y in range(8):
            for x in range(8):
                if x < 2 or x >= 6 or y < 2 or y >= 6:
                    self.assertEqual(result.getpixel((x, y)), nearest.getpixel((x, y)))
        for y in range(4):
            for x in range(4):
                source.putpixel((x, y), (x * 60, y * 60, x + y, 128))
        self.assertEqual(art.pixel_edges_2x(source).tobytes(), source.resize((8, 8), Image.Resampling.NEAREST).tobytes())

    def test_pixel_edges_reject_other_scales_and_model_profile(self):
        for size, options in (((16, 16), self.options(pixel_edges=True)),
                              ((8, 8), self.options(pixel_edges=True, profile="model"))):
            with self.assertRaisesRegex(ValueError, "--pixel-edges requires"):
                art.render_master(self.edge_fixture(), size, options)

    def test_pixel_edges_atlas_matches_independent_cells(self):
        source = Image.new("RGBA", (8, 4), (255, 0, 255, 128))
        source.paste(self.edge_fixture(), (0, 0))
        result, _, _ = art.render_master(source, (16, 8), self.options(pixel_edges=True,
            atlas_regions=self.regions([[0, 0, 4, 4], [4, 0, 4, 4]])))
        self.assertEqual(result.crop((0, 0, 8, 8)).tobytes(), art.pixel_edges_2x(self.edge_fixture()).tobytes())
        self.assertEqual(result.crop((8, 0, 16, 8)).tobytes(), bytes((255, 0, 255, 128)) * 64)


if __name__ == "__main__":
    unittest.main()
