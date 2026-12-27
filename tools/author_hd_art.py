#!/usr/bin/env python3
"""Export and author a DDS replacement for the native PC texture consumer."""
from __future__ import annotations

import argparse
import io
import json
from pathlib import Path
import os
import re
import subprocess
import struct
import sys
import tempfile

from PIL import Image
import numpy as np

from build_texture_localization import encode_bc3
from extract_texture_localization import ELF_SHA256, decode_tm2, preview_rgba, sha
from index_hd_pack import PALETTED, parse_name, read_dds


# The renderer's per-submit arena is at most 32 MiB and also needs
# room for other submission data. This bound leaves its fixed 1 MiB reserve.
MAX_AXIS = 8192
MAX_PAYLOAD_BYTES = 31 << 20
RAW_FORMATS = {"RGBA8_UNORM": "RGBA", "BGRA8_UNORM": "BGRA"}
NATIVE_FORMATS = {"BC1_UNORM", "BC2_UNORM", "BC3_UNORM"} | RAW_FORMATS.keys()
PROJECT = Path(__file__).resolve().parents[1]
WITNESS_FORMAT = "at1-texture-source-key-witness-v1"


def read_bounded(path, maximum):
    with path.open("rb") as stream:
        data = stream.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError(f"input exceeds {maximum} bytes: {path}")
    return data


def unique_match(rows, description, predicate):
    matches = [row for row in rows if predicate(row)]
    if len(matches) != 1:
        raise ValueError(f"expected exactly one {description}, found {len(matches)}")
    return matches[0]


def checked_key(name):
    key = parse_name(name)
    if key["psm"] not in PALETTED | {0} or max(key["tw"], key["th"]) > 10:
        raise ValueError("unsupported native GS replacement key")
    return key


def catalog_source(catalog_path, identity):
    catalog = read_bounded(catalog_path, 32 << 20)
    inventory = json.loads(catalog)
    if (inventory["format"] != "at1-texture-source-inventory-v1" or
            inventory["elf_sha256"] != ELF_SHA256):
        raise ValueError("unsupported source catalog or retail binding")
    row = unique_match(inventory["entries"], f"decoded TIM2 entry for {identity}", lambda row:
        row.get("status") == "decoded" and identity in (row["id"], row["member_name"] or row["root_name"])
        and Path(row["source_tm2"]).suffix.lower() == ".tm2")
    directory = catalog_path.resolve(strict=True).parent
    original = (directory / row["source_tm2"]).resolve(strict=True)
    if not original.is_relative_to(directory):
        raise ValueError("source catalog TIM2 path escapes its directory")
    data = read_bounded(original, 8 << 20)
    return row, original, data, catalog, directory


def read_source(args):
    if args.dds:
        if args.asset or args.witness:
            raise ValueError("--asset and --witness are for --catalog")
        original = args.dds.resolve(strict=True)
        data = read_bounded(original, 128 << 20)
        key = checked_key(original.name)
        metadata = read_dds(data[:148], len(data))
        if metadata["color_format"] not in NATIVE_FORMATS or metadata["alpha_mode"] in (2, 4):
            raise ValueError("unsupported native source DDS")
        check_size((metadata["width"], metadata["height"]), key, raw=metadata["color_format"] in RAW_FORMATS)
        source = decode_dds(data, metadata)
        provenance = {"kind": "existing-dds", "filename": original.name, "sha256": sha(data)}
        roots = [original.parent]
        roots.extend(parent.parent for parent in original.parents if parent.name.lower() == "replacements")
        return source, key, provenance, roots

    if not args.asset or not args.witness:
        raise ValueError("--catalog requires --asset and --witness")
    row, _, data, catalog, directory = catalog_source(args.catalog, args.asset)
    digest = sha(data)
    witness = read_bounded(args.witness, 32 << 20)
    parsed_witness = json.loads(witness)
    if parsed_witness["format"] != WITNESS_FORMAT:
        raise ValueError("unsupported native source witness format")
    proof = unique_match(parsed_witness["rows"], "source-key witness",
                         lambda item: item["id"] == row["id"])
    if proof["source_sha256"] != digest or row["decoded_sha256"] != digest:
        raise ValueError("TIM2 bytes differ from catalog or source-key witness")
    key = checked_key(proof["key"] + ".dds")
    if key["region_width"] or key["region_height"]:
        raise ValueError("a full TIM2 export cannot author a cropped source key")
    if len(data) < 64 or data[4] not in (3, 4) or data[32] != 0:
        raise ValueError("unsupported TIM2 version or picture format")
    source, metadata = decode_tm2(data)
    if source.size != (key["source_width"], key["source_height"]):
        raise ValueError("TIM2 dimensions differ from the witnessed GS source")
    psm = key["psm"]
    formats = {4: {0x14, 0x24, 0x2c}, 5: {0x13, 0x1b}}
    if psm not in formats[metadata["image_type"]]:
        raise ValueError("witness format differs from the indexed TIM2 bit depth")
    provenance = {"kind": "retail-tim2", "name": row["member_name"] or row["root_name"],
                  "id": row["id"], "sha256": digest, "catalog_sha256": sha(catalog),
                  "witness_sha256": sha(witness), "method": parsed_witness.get("method"),
                  "actual_game_draw_observed": proof.get("actual_game_draw_observed") is True}
    return source, key, provenance, [directory]


def check_size(size, key, *, raw=False):
    width, height = size
    sw, sh = key["source_width"], key["source_height"]
    payload_size = width * height * 4 if raw else ((width + 3) // 4) * ((height + 3) // 4) * 16
    if (not 1 <= width <= MAX_AXIS or not 1 <= height <= MAX_AXIS or
            payload_size > MAX_PAYLOAD_BYTES):
        raise ValueError("image exceeds native HD dimension or submission bounds")
    if width % sw or height % sh or width // sw != height // sh:
        raise ValueError(f"image needs a uniform positive integer scale of the GS source {sw}x{sh}")


def encode_rgba8(image):
    if image.mode != "RGBA":
        raise ValueError("RGBA8 requires RGBA")
    header = bytearray(128)
    header[:4] = b"DDS "
    struct.pack_into("<7I", header, 4, 124, 0x100f, image.height, image.width, image.width * 4, 0, 0)
    struct.pack_into("<8I", header, 76, 32, 0x41, 0, 32, 0xff, 0xff00, 0xff0000, 0xff000000)
    struct.pack_into("<I", header, 108, 0x1000)
    return bytes(header) + image.tobytes()


def decode_dds(data, metadata):
    raw_mode = RAW_FORMATS.get(metadata["color_format"])
    if raw_mode:
        mip = metadata["mips"][0]
        return Image.frombytes("RGBA", (metadata["width"], metadata["height"]),
                               data[mip["offset"]:mip["offset"] + mip["size"]], "raw", raw_mode)
    with Image.open(io.BytesIO(data), formats=["DDS"]) as image:
        return image.convert("RGBA")


def read_png(path, size, *, mask=False):
    data = read_bounded(path, 128 << 20)
    with Image.open(io.BytesIO(data), formats=["PNG"]) as image:
        if image.size != size or getattr(image, "n_frames", 1) != 1:
            raise ValueError(f"PNG must be a single image of {size[0]}x{size[1]}: {path}")
        if mask and image.mode != "L":
            raise ValueError("alpha mask must be an 8-bit grayscale PNG containing raw GS values")
        return image.copy() if mask else image.convert("RGB"), sha(data)


def atlas_regions(path, source_size):
    """Explicit isolated source rectangles; never infer atlas cells from colour."""
    if path is None:
        return None, None
    data = read_bounded(path, 1 << 20)
    rows = json.loads(data)
    if not isinstance(rows, list) or not 1 <= len(rows) <= 1024:
        raise ValueError("atlas regions must be a nonempty JSON list (at most 1024 rectangles)")
    boxes = []
    for row in rows:
        if (not isinstance(row, list) or len(row) != 4 or
                any(type(value) is not int for value in row)):
            raise ValueError("atlas region must be [x, y, width, height] in source pixels")
        x, y, width, height = row
        if x < 0 or y < 0 or width < 3 or height < 3 or x + width > source_size[0] or y + height > source_size[1]:
            raise ValueError("atlas region must fit the source and contain a one-pixel guard plus an interior")
        box = (x, y, x + width, y + height)
        if any(x < b[2] and box[2] > b[0] and y < b[3] and box[3] > b[1] for b in boxes):
            raise ValueError("atlas regions must not overlap")
        boxes.append(box)
    return boxes, sha(data)


def pixel_edges_2x(source):
    """Conservative equality-only corner reconstruction, never new colours.

    Unlike unrestricted Scale2x, neighbours may replace RGB only when their
    alpha equals the centre's. Coverage and the outer source-pixel border stay
    nearest; isolated atlas cells call this independently.
    """
    pixels = np.asarray(source.convert("RGBA"), dtype=np.uint8)
    output = np.repeat(np.repeat(pixels, 2, axis=0), 2, axis=1)
    if source.width < 3 or source.height < 3:
        return Image.fromarray(output)
    centre = pixels[1:-1, 1:-1]
    above, below = pixels[:-2, 1:-1], pixels[2:, 1:-1]
    left, right = pixels[1:-1, :-2], pixels[1:-1, 2:]
    equal = lambda a, b: np.all(a == b, axis=2)
    corner = ~equal(above, below) & ~equal(left, right)
    for dy, dx, first, second in ((0, 0, left, above), (0, 1, above, right),
                                   (1, 0, left, below), (1, 1, below, right)):
        use = corner & equal(first, second) & (first[:, :, 3] == centre[:, :, 3])
        target = output[2 + dy:-2:2, 2 + dx:-2:2]
        target[use] = first[use]
    return Image.fromarray(output)


def render_master(source, size, args):
    alpha = source.getchannel("A").resize(size, Image.Resampling.NEAREST)
    inputs = {}
    profile = getattr(args, "profile", "painted2d")
    smooth = getattr(args, "smooth", False)
    pixel_edges = getattr(args, "pixel_edges", False)
    if pixel_edges and (profile != "painted2d" or size != (source.width * 2, source.height * 2)):
        raise ValueError("--pixel-edges requires --profile painted2d and --scale 2")
    boxes, regions_hash = atlas_regions(getattr(args, "atlas_regions", None), source.size)
    if regions_hash:
        inputs["atlas_regions_sha256"] = regions_hash
        inputs["atlas_guard_source_pixels"] = 1
    nearest = source.resize(size, Image.Resampling.NEAREST).convert("RGB")
    if args.master:
        rgb, inputs["master_sha256"] = read_png(args.master, size)
        method = "imported-png"
    else:
        hard = args.nearest or (profile == "painted2d" and not smooth)
        kernel = Image.Resampling.NEAREST if hard else Image.Resampling.LANCZOS
        # Pillow resamples RGBA in premultiplied space for the Lanczos path.
        rgb = nearest.copy() if boxes or hard else source.resize(size, kernel).convert("RGB")
        method = "nearest" if hard else "lanczos-rgb-nearest-alpha"
        if pixel_edges:
            rgb = nearest.copy() if boxes else pixel_edges_2x(source).convert("RGB")
            method = "palette-edges-2x-nearest-alpha"
    if boxes:
        # Keep UV layout, gutters and a one-source-texel perimeter exactly as
        # nearest. Filter each cell independently, never across neighbouring art.
        # An imported master contributes interiors only, not unreviewed gutters.
        composed = nearest.copy()
        scale = size[0] // source.width
        for x0, y0, x1, y1 in boxes:
            if getattr(args, "dds_format", "bc3") == "bc3" and any((edge * scale) % 4 for edge in (x0, y0, x1, y1)):
                raise ValueError("scaled atlas boundaries must align to BC3 four-pixel blocks")
            interior = ((x0 + 1) * scale, (y0 + 1) * scale,
                        (x1 - 1) * scale, (y1 - 1) * scale)
            if args.master:
                patch = rgb.crop(interior)
            else:
                original_cell = source.crop((x0, y0, x1, y1))
                cell = (pixel_edges_2x(original_cell) if pixel_edges else original_cell.resize(
                    ((x1 - x0) * scale, (y1 - y0) * scale), kernel)).convert("RGB")
                patch = cell.crop((scale, scale, cell.width - scale, cell.height - scale))
            composed.paste(patch, interior[:2])
        rgb = composed
        method += "-isolated-atlas"
    if args.alpha_mask:
        alpha, inputs["alpha_mask_sha256"] = read_png(args.alpha_mask, size, mask=True)
    rgb.putalpha(alpha)
    return rgb, method, inputs


def build(args):
    source, key, provenance, protected = read_source(args)
    output = args.output.resolve()
    if any(output.is_relative_to(root) for root in protected):
        raise ValueError("output must be outside the existing texture pack or source catalog")

    base = {"format": "at1-hd-art-v1", "source": provenance,
            "original_size": list(source.size), "key": key["lookup_name"],
            "source_size": [key["source_width"], key["source_height"]]}
    if args.action == "export":
        output.mkdir()
        source.convert("RGB").save(output / "source-rgb.png")
        source.getchannel("A").save(output / "source-alpha-raw.png")
        preview_rgba(source).save(output / "source-preview.png")
        report = base
    else:
        if args.scale < 1:
            raise ValueError("--scale must be a positive integer")
        size = (source.width * args.scale, source.height * args.scale)
        raw = args.dds_format == "rgba8"
        check_size(size, key, raw=raw)
        if not raw and (size[0] % 4 or size[1] % 4):
            raise ValueError("BC3 authoring requires dimensions divisible by four")
        master, method, inputs = render_master(source, size, args)
        data = encode_rgba8(master) if raw else encode_bc3(master)
        metadata = read_dds(data[:148], len(data))
        decoded = decode_dds(data, metadata)
        path = f"replacements/{key['lookup_name']}.dds"
        report = {**base, "profile": args.profile, "method": method, **inputs, "size": list(size),
                  "alpha": "authored-raw-mask" if args.alpha_mask else "nearest-original-raw",
                  "master_alpha_range": list(master.getchannel("A").getextrema()),
                  "dds_alpha_range": list(decoded.getchannel("A").getextrema()),
                  "dds": path, "dds_format": metadata["color_format"], "dds_sha256": sha(data)}
        # Bind runtime sampling policy to the exact base payload and native
        # format, not a filename hint or an inferred asset category.
        mip = metadata["mips"][0]
        payload_digest = sha(data[mip["offset"]:mip["offset"] + mip["size"]])
        style = (f"AT1STYLE1 {key['lookup_name']} {size[0]} {size[1]} {4 if raw else 3} "
                 f"{payload_digest} {args.profile}\n")
        report["style"] = path + ".at1style"
        report["base_payload_sha256"] = payload_digest
        output.mkdir()
        preview_rgba(decoded).save(output / "replacement-preview.png")
        # Publish the DDS last so a failed export cannot leave an indexed partial file.
        pending = output / ".pending"
        pending.write_bytes(data)
        (output / "replacements").mkdir()
        (output / report["style"]).write_text(style, encoding="ascii")
        (output / "art-receipt.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        pending.rename(output / path)
        return report

    (output / "art-receipt.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


def generate_witness(args):
    row, _, data, _, directory = catalog_source(args.catalog, args.asset)
    if sha(data) != row["decoded_sha256"]:
        raise ValueError("TIM2 bytes differ from catalog")
    if len(data) < 64 or data[4] not in (3, 4) or data[32] != 0:
        raise ValueError("unsupported TIM2 version or picture format")
    _, metadata = decode_tm2(data)
    psm = (int(metadata["tex0"], 16) >> 20) & 63
    runtime = PROJECT / "upstream/runtime/runtime"
    gpu = runtime / "src/render/gpu"
    helper = PROJECT / "tools/texture_localization_variants_cpu.cpp"
    flags = ["-std=c++20", "-O1", "-ffp-contract=off", "-pthread",
             "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
             "-Wno-missing-field-initializers"]
    core = runtime.parent / "core"
    includes = (gpu, runtime / "src", runtime / "include", runtime.parent / "engine/include",
                core / "runtime/src/render/gpu", core / "runtime/include", core / "engine/include",
                PROJECT / "native", PROJECT / "tests", args.vulkan_include)
    env = {key: value for key, value in os.environ.items() if not key.startswith("PS2_")}
    output = args.output.resolve()
    if output.is_relative_to(directory) or output.exists():
        raise ValueError("witness must be a fresh file outside the source catalog")
    with tempfile.TemporaryDirectory(prefix="at1-art-probe-") as tmp:
        temp = Path(tmp)
        binary = temp / "texture-key"
        subprocess.run([args.cxx, *flags, *("-I" + str(path) for path in includes),
                        str(helper), str(gpu / "at1_hd_textures.cpp"), "-o", str(binary)],
                       check=True, timeout=180)
        textures = temp / "textures"
        textures.mkdir()
        # Enable upload tracking with one valid CT32 sentinel. The indexed
        # probe cannot match it, leaving native hash generation independent.
        (textures / "0-00000000.dds").write_bytes(encode_bc3(Image.new("RGBA", (4, 4))))
        admitted = temp / "source.tm2"
        admitted.write_bytes(data)
        run = subprocess.run([str(binary), str(admitted), f"{psm:x}", str(textures)],
                             env=env, text=True, capture_output=True, check=False, timeout=30)
        if run.returncode:
            raise ValueError(f"native texture probe failed: {run.stderr.strip()}")
        match = re.search(r"^SOURCE_UPLOAD_KEY (\S+) indexed_match=0 ", run.stdout, re.MULTILINE)
        if not match:
            raise ValueError("native texture probe did not produce a key")
    key = checked_key(match[1] + ".dds")
    report = {"format": WITNESS_FORMAT,
              "method": "native CPU upload and CLUT probe, full-level TIM2 with no mipmaps",
              "rows": [{"id": row["id"], "source_sha256": sha(data),
                        "key": key["lookup_name"], "actual_game_draw_observed": False}]}
    with output.open("x", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2)
        stream.write("\n")
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest="action", required=True)
    for action in ("export", "build"):
        command = subcommands.add_parser(action)
        source = command.add_mutually_exclusive_group(required=True)
        source.add_argument("--catalog", type=Path, help="catalog.json from extract_texture_localization.py")
        source.add_argument("--dds", type=Path, help="existing keyed replacement DDS")
        command.add_argument("--asset", help="exact catalog member name or rNNNN-mN ID")
        command.add_argument("--witness", type=Path, help="native texture source-key witness")
        command.add_argument("--output", type=Path, required=True, help="new directory under an existing parent")
        if action == "build":
            command.add_argument("--scale", type=int, required=True, help="scale relative to selected input")
            command.add_argument("--dds-format", choices=("bc3", "rgba8"), default="bc3",
                                 help="BC3 (default) or lossless raw RGBA8 for selected artwork")
            artist = command.add_mutually_exclusive_group()
            artist.add_argument("--master", type=Path, help="RGB artwork PNG at the requested output size")
            artist.add_argument("--nearest", action="store_true", help="nearest instead of Lanczos RGB")
            artist.add_argument("--smooth", action="store_true", help="explicitly opt painted RGB into Lanczos; alpha remains nearest")
            artist.add_argument("--pixel-edges", action="store_true", help="opt-in palette-only 2x corner reconstruction for pixel art; keeps alpha and borders")
            command.add_argument("--profile", choices=("painted2d", "model"), default="painted2d",
                                 help="painted2d defaults to nearest; model defaults to Lanczos RGB")
            command.add_argument("--atlas-regions", type=Path,
                                 help="JSON list of [x,y,width,height] source rectangles; isolate filtering and protect borders/gutters")
            command.add_argument("--alpha-mask", type=Path, help="optional grayscale PNG of raw GS alpha")
    witness = subcommands.add_parser("witness", help="derive a full-level key with the native CPU probe on Linux/WSL")
    witness.add_argument("--catalog", type=Path, required=True)
    witness.add_argument("--asset", required=True)
    witness.add_argument("--output", type=Path, required=True)
    witness.add_argument("--cxx", default="clang++")
    witness.add_argument("--vulkan-include", type=Path, default=PROJECT / "upstream/runtime/core/engine/vulkan/include")

    args = parser.parse_args(argv)
    try:
        report = generate_witness(args) if args.action == "witness" else build(args)
        print(json.dumps(report, indent=2))
    except (KeyError, OSError, TypeError, ValueError, subprocess.SubprocessError) as exc:
        print(f"hd art: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

