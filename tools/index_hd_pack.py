#!/usr/bin/env python3
"""Read-only, SHA-256-bound PCSX2 DDS intake. This is not renderer integration.

DDS blocks and existing mipmaps are never decoded, rewritten or copied. See
../docs/content/textures/hd-textures.md for the upstream contracts and native integration seam.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys

FORMAT = "artonelico-hd-pack-index-v1"
NAME = re.compile(r"([0-9a-fA-F]{1,16})(?:-([0-9a-fA-F]{1,16}))?"
                  r"(?:-r([0-9]+x[0-9]+|[0-9a-fA-F]{1,16}))?-([0-9a-fA-F]{8})\.dds", re.I)
SERIAL = re.compile(r"[A-Z]{4}-[0-9]{5}")
PALETTED = {0x13, 0x14, 0x1B, 0x24, 0x2C}
# Block-compressed 2D formats for archival inspection; some are not native formats.
LEGACY = {b"DXT1": ("BC1_UNORM", 8), b"DXT3": ("BC2_UNORM", 16),
          b"DXT5": ("BC3_UNORM", 16), b"ATI1": ("BC4_UNORM", 8),
          b"BC4U": ("BC4_UNORM", 8), b"BC4S": ("BC4_SNORM", 8),
          b"ATI2": ("BC5_UNORM", 16), b"BC5U": ("BC5_UNORM", 16),
          b"BC5S": ("BC5_SNORM", 16)}
DXGI = {71: ("BC1_UNORM", 8), 72: ("BC1_UNORM_SRGB", 8),
        74: ("BC2_UNORM", 16), 75: ("BC2_UNORM_SRGB", 16),
        77: ("BC3_UNORM", 16), 78: ("BC3_UNORM_SRGB", 16),
        80: ("BC4_UNORM", 8), 81: ("BC4_SNORM", 8),
        83: ("BC5_UNORM", 16), 84: ("BC5_SNORM", 16),
        95: ("BC6H_UF16", 16), 96: ("BC6H_SF16", 16),
        98: ("BC7_UNORM", 16), 99: ("BC7_UNORM_SRGB", 16)}


RAW_DXGI = {28: "RGBA8_UNORM", 87: "BGRA8_UNORM"}
RAW_MASKS = {(0xff, 0xff0000): "RGBA8_UNORM", (0xff0000, 0xff): "BGRA8_UNORM"}


class FormatError(ValueError):
    pass


def canonical(value) -> bytes:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def file_hash(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def parse_name(name: str) -> dict:
    """Normalize observed legacy names to PCSX2's current mip-zero lookup key.

    Full-region legacy words contain signed 16-bit min/max bounds; absent axes
    have zero width/height and use TW/TH. Bit 14 (old TCC) is ignored upstream.
    Separate -mipN files are intentionally rejected, not silently treated as base.
    """
    match = NAME.fullmatch(name)
    if not match:
        raise FormatError(f"Not a supported base-level PCSX2 DDS name: {name}")
    tex, clut, region, raw_bits = match.groups()
    region = region.lower() if region else None
    bits = int(raw_bits, 16) & ~(1 << 14)
    psm, tw, th = bits & 63, (bits >> 6) & 15, (bits >> 10) & 15
    if psm not in PALETTED | {0, 1, 2, 0xA, 0x30, 0x31, 0x32, 0x3A}:
        raise FormatError(f"Unsupported PSM 0x{psm:x}: {name}")
    if (psm in PALETTED) != (clut is not None):
        raise FormatError(f"Palette hash/PSM mismatch: {name}")
    rw = rh = 0
    bounds = None
    if region:
        if "x" in region:
            rw, rh = map(int, region.split("x"))
        else:
            packed = int(region, 16)
            bounds = list(struct.unpack("<4h", packed.to_bytes(8, "little")))
            rw, rh = bounds[1] - bounds[0], bounds[3] - bounds[2]
        if rw < 0 or rh < 0 or rw > 65535 or rh > 65535 or not (rw or rh):
            raise FormatError(f"Invalid source region: {name}")
    tex_hash = f"{int(tex, 16):x}"
    clut_hash = f"{int(clut, 16):x}" if clut else "0"
    stem = tex_hash + (f"-{clut_hash}" if psm in PALETTED else "")
    if rw or rh:
        stem += f"-r{rw}x{rh}"
    stem += f"-{bits:08x}"
    return {"tex0_hash": tex_hash, "clut_hash": clut_hash, "raw_bits": raw_bits.lower(),
            "bits": f"{bits:08x}", "psm": psm, "tw": tw, "th": th,
            "ta0": (bits >> 15) & 255, "aem": (bits >> 23) & 1, "ta1": bits >> 24,
            "region_width": rw, "region_height": rh, "legacy_region_bounds": bounds,
            "source_width": rw or (1 << tw), "source_height": rh or (1 << th),
            "miplevel": 0, "lookup_name": stem}


def read_dds(header: bytes, file_size: int) -> dict:
    """Validate exact payload/mip extents without reading any pixel data."""
    if len(header) < 128 or header[:4] != b"DDS ":
        raise FormatError("Missing/truncated DDS header")
    fields = struct.unpack_from("<31I", header, 4)
    size, flags, height, width, pitch, depth, mip_count = fields[:7]
    pf_size, pf_flags = fields[18:20]
    caps, caps2 = fields[26:28]
    if size != 124 or pf_size != 32:
        raise FormatError("Invalid required DDS header fields")
    fourcc = header[84:88]
    offset, dxgi, alpha_mode = 128, None, None
    raw = pf_flags == 0x41 or (fourcc == b"DX10" and len(header) >= 148
                              and struct.unpack_from("<I", header, 128)[0] in RAW_DXGI)
    if raw:
        # Mirror the native reader's raw 32-bit UNORM envelope. Caps and
        # mip-count flags are advisory, but shape, pitch and extent are not.
        if (flags & 6 != 6 or not 1 <= width <= 8192 or not 1 <= height <= 8192 or
                depth not in (0, 1) or caps2 or flags & 0x800000 or
                (flags & 0x20000 and not mip_count) or
                mip_count > max(width, height).bit_length()):
            raise FormatError("Invalid native raw DDS dimensions/flags/mips")
        if not flags & 8 or flags & 0x80000 or pitch != width * 4:
            raise FormatError("DDS raw row pitch must be exactly width * 4")
        if fourcc == b"DX10":
            if len(header) < 148:
                raise FormatError("Truncated DX10 header")
            dxgi, dimension, misc, array_size, alpha_mode = struct.unpack_from("<5I", header, 128)
            if (pf_flags & ~1 != 4 or dxgi not in RAW_DXGI or dimension != 3 or
                    misc or array_size != 1 or alpha_mode not in (0, 1)):
                raise FormatError("Unsupported native raw DX10 shape/alpha")
            fmt = RAW_DXGI[dxgi], 4
            offset = 148
        else:
            bit_count, red, green, blue, alpha = fields[21:26]
            color = RAW_MASKS.get((red, blue))
            if fourcc != b"\0"*4 or bit_count != 32 or green != 0xff00 or alpha != 0xff000000 or not color:
                raise FormatError("Unsupported native raw DDS color masks")
            fmt = color, 4
    else:
        if flags & 0x1007 != 0x1007:
            raise FormatError("Invalid required DDS header fields")
        if not width or not height or width > 65536 or height > 65536:
            raise FormatError("DDS dimensions out of intake bounds (1..65536)")
        if depth not in (0, 1) or caps2 != 0 or not caps & 0x1000 or pf_flags != 4:
            raise FormatError("Only FOURCC, non-cubemap, non-volume DDS textures are supported")
        if bool(flags & 0x20000) != bool(mip_count) or mip_count > max(width, height).bit_length():
            raise FormatError("Inconsistent DDS mip count/flags")
        if mip_count > 1 and caps & 0x400008 != 0x400008:
            raise FormatError("Mip chain requires DDSCAPS_COMPLEX and DDSCAPS_MIPMAP")
    levels = max(1, mip_count)
    if not raw and fourcc == b"DX10":
        if len(header) < 148:
            raise FormatError("Truncated DX10 header")
        dxgi, dimension, misc, array_size, misc2 = struct.unpack_from("<5I", header, 128)
        if dimension != 3 or misc != 0 or array_size != 1 or misc2 & ~7 or misc2 & 7 > 4:
            raise FormatError("Only a single 2D DX10 DDS with a defined alpha mode is supported")
        fmt = DXGI.get(dxgi)
        offset, alpha_mode = 148, misc2 & 7
    elif not raw:
        fmt = LEGACY.get(fourcc)
    if fmt is None:
        raise FormatError(f"Unsupported compressed DDS format: {fourcc!r}, DXGI={dxgi}")
    color_format, block_bytes = fmt
    mips = []
    for level in range(levels):
        w, h = max(1, width >> level), max(1, height >> level)
        block_extent = 1 if raw else 4
        row_bytes = ((w + block_extent - 1) // block_extent) * block_bytes
        payload_size = row_bytes * ((h + block_extent - 1) // block_extent)
        mips.append({"level": level, "width": w, "height": h, "offset": offset,
                     "size": payload_size, "row_bytes": row_bytes})
        offset += payload_size
    if offset != file_size:
        raise FormatError(f"DDS payload size mismatch: expected {offset}, got {file_size}")
    if flags & 0x80000 and pitch != mips[0]["size"]:
        raise FormatError("DDS linear size disagrees with the base-level payload")
    return {"width": width, "height": height, "fourcc": None if raw and dxgi is None else fourcc.decode("ascii"),
            "color_format": color_format, "dxgi_format": dxgi,
            "color_space": "explicit_srgb" if color_format.endswith("SRGB") else
                           ("unspecified_legacy" if dxgi is None else "explicit_non_srgb"),
            "alpha_mode": alpha_mode, "mip_count_field": mip_count, "mip_levels": levels,
            "flags": flags, "caps": caps, "mips": mips}


def regular_files(root: Path) -> list[Path]:
    files = []
    def walk_error(error):
        raise error
    for directory, dirs, names in os.walk(root, followlinks=False, onerror=walk_error):
        for name in dirs + names:
            p = Path(directory) / name
            if p.is_symlink():
                raise FormatError(f"Symlinks are not allowed in pack: {p}")
        for name in names:
            p = Path(directory) / name
            if not p.is_file():
                raise FormatError(f"Not a regular pack file: {p}")
            if p.suffix.lower() != ".dds":
                raise FormatError(f"Unexpected non-DDS pack file: {p}")
            files.append(p)
    if not files:
        raise FormatError("Empty pack")
    return sorted(files, key=lambda p: p.relative_to(root).as_posix())


def bound_content(index: dict) -> dict:
    """Absolute paths are hints; identities bind bytes, names and metadata."""
    return {k: v for k, v in index.items() if k not in ("index_sha256", "pack_root", "source_elf_path")}


def build_index(root: Path, source_elf: Path, source_serial: str, pack_serial: str) -> dict:
    if not SERIAL.fullmatch(source_serial) or not SERIAL.fullmatch(pack_serial):
        raise FormatError("Serial must have form SLPS-25604 (four uppercase letters, five digits)")
    root = root.absolute()
    if root.is_symlink() or not root.is_dir():
        raise FormatError("Pack root must be an existing, non-symlink directory")
    root = root.resolve()
    if source_elf.is_symlink() or not source_elf.is_file():
        raise FormatError("Source ELF must be a regular non-symlink file")
    with source_elf.open("rb") as stream:
        if stream.read(6) != b"\x7fELF\x01\x01":
            raise FormatError("Source must be a little-endian ELF32")
    entries, keys, case_names = [], set(), set()
    for path in regular_files(root):
        name = path.relative_to(root).as_posix()
        key = parse_name(path.name)
        if key["lookup_name"] in keys or name.casefold() in case_names:
            raise FormatError(f"Ambiguous replacement key or case-insensitive path: {name}")
        keys.add(key["lookup_name"])
        case_names.add(name.casefold())
        before = path.stat()
        with path.open("rb") as stream:
            header = stream.read(148)
            dds = read_dds(header, before.st_size)
            stream.seek(0)
            sha = hashlib.file_digest(stream, "sha256").hexdigest()
        after = path.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise FormatError(f"Pack changed during intake: {name}")
        entries.append({"path": name, "size": before.st_size, "sha256": sha, "key": key, "dds": dds})
    summary = {"files": len(entries), "bytes": sum(e["size"] for e in entries),
               "dimensions": dict(sorted(Counter(f'{e["dds"]["width"]}x{e["dds"]["height"]}' for e in entries).items())),
               "color_formats": dict(sorted(Counter(e["dds"]["color_format"] for e in entries).items())),
               "mip_levels": dict(sorted(Counter(str(e["dds"]["mip_levels"]) for e in entries).items())),
               "psm": dict(sorted(Counter(f'{e["key"]["psm"]:02x}' for e in entries).items())),
               "region_names": sum(bool(e["key"]["region_width"] or e["key"]["region_height"]) for e in entries)}
    index = {"format": FORMAT, "pack_root": str(root), "pack_serial_declared": pack_serial,
             "source_elf_path": str(source_elf.resolve()), "source_serial_declared": source_serial,
             "source_elf_sha256": file_hash(source_elf), "source_elf_bytes": source_elf.stat().st_size,
             "serial_mismatch": source_serial != pack_serial,
             "compatibility": "unverified_no_native_texture_matches_recorded",
             "summary": summary, "entries": entries}
    index["index_sha256"] = hashlib.sha256(canonical(bound_content(index))).hexdigest()
    return index


def verify_index(index: dict, root: Path, source_elf: Path) -> dict:
    if not isinstance(index, dict) or index.get("format") != FORMAT:
        raise FormatError("Unsupported index format")
    if index.get("index_sha256") != hashlib.sha256(canonical(bound_content(index))).hexdigest():
        raise FormatError("Index content digest mismatch")
    rebuilt = build_index(root, source_elf, index["source_serial_declared"], index["pack_serial_declared"])
    if bound_content(rebuilt) != bound_content(index):
        raise FormatError("Source ELF or pack drift: names, bytes or metadata changed")
    return rebuilt["summary"]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    create = sub.add_parser("index", help="stream-hash DDS files and create a private manifest")
    create.add_argument("pack_root", type=Path)
    create.add_argument("--source-elf", required=True, type=Path)
    create.add_argument("--source-serial", required=True)
    create.add_argument("--pack-serial", required=True)
    create.add_argument("--out", required=True, type=Path)
    verify = sub.add_parser("verify", help="rehash exact source/pack; detect payload and inventory drift")
    verify.add_argument("index", type=Path)
    verify.add_argument("--pack-root", required=True, type=Path)
    verify.add_argument("--source-elf", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "index":
            if args.out.resolve().is_relative_to(args.pack_root.resolve()):
                raise FormatError("Index output must be outside the read-only pack")
            if args.out.exists() or args.out.is_symlink():
                raise FormatError("Refusing to overwrite existing output")
            index = build_index(args.pack_root, args.source_elf, args.source_serial, args.pack_serial)
            args.out.parent.mkdir(parents=True, exist_ok=True)
            with args.out.open("x", encoding="utf-8") as stream:
                json.dump(index, stream, indent=2, ensure_ascii=True)
                stream.write("\n")
            print(json.dumps({"index_sha256": index["index_sha256"], "summary": index["summary"],
                              "serial_mismatch": index["serial_mismatch"], "compatibility": index["compatibility"]}, indent=2))
        else:
            index = json.loads(args.index.read_text(encoding="utf-8"))
            print(json.dumps({"verified": True, "summary": verify_index(index, args.pack_root, args.source_elf)}, indent=2))
    except (OSError, ValueError, KeyError, TypeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
