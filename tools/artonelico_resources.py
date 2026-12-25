#!/usr/bin/env python3
"""Read-only AT1 resource discovery, lossless EVD IO and source-bound overlays.

No game binaries are bundled. Index/EVD contracts and their evidence are in
../docs/localization-workflow/ar-tonelico.md. Script opcodes and ASCII text runs remain opaque.
This is NOT an ISO/RPK repacker or a Cyrillic font patch.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import struct
import sys
import unicodedata
# Keep explicit spec_from_file_location consumers independent of sys.path.
def _load_lzr_codec():
    import importlib.util
    spec = importlib.util.spec_from_file_location('at1_lzr', Path(__file__).with_name('at1_lzr.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.decompress_lzr


_decode_lzr = _load_lzr_codec()

SECTOR = 2048
CATALOG_FORMAT = "artonelico-source-catalog-v1"
OVERLAY_FORMAT = "artonelico-native-overlay-v1"
ID_ROW = re.compile(rb'\s*\{\s*"([^"\r\n]+)"\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*\},\s*')


class FormatError(ValueError):
    pass


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def file_digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def safe_name(name: str) -> str:
    if not isinstance(name, str):
        raise FormatError('Resource name must be a string')
    p = PurePosixPath(name)
    if (not name or not name.isascii() or "\\" in name or ":" in name
            or p.is_absolute() or any(s in ("", ".", "..") for s in name.split("/"))
            or any(ord(c) < 32 or ord(c) == 127 for c in name)):
        raise FormatError(f"Unsafe resource name: {name!r}")
    return name


@dataclass(frozen=True)
class Entry:
    name: str
    sector: int
    size: int
    table_offset: int | None = None

    @property
    def offset(self) -> int:
        return self.sector * SECTOR


def validate_index(entries: list[Entry], rpk_size: int) -> list[Entry]:
    if not entries:
        raise FormatError("Empty resource index")
    names = set()
    previous_end = 0
    for entry in entries:
        safe_name(entry.name)
        if entry.name.casefold() in names:
            raise FormatError(f"Duplicate resource name: {entry.name}")
        names.add(entry.name.casefold())
        if entry.sector < 0 or entry.size <= 0 or entry.offset + entry.size > rpk_size:
            raise FormatError(f"Resource out of bounds: {entry.name}")
        if entry.offset < previous_end:
            raise FormatError(f"Overlapping or unsorted resource: {entry.name}")
        previous_end = entry.offset + entry.size
    return entries


def read_id(data: bytes, rpk_size: int) -> list[Entry]:
    entries = []
    cursor = 0
    while cursor < len(data):
        match = ID_ROW.match(data, cursor)
        if match is None:
            if not data[cursor:].strip():
                break
            raise FormatError(f"Unrecognized RPK.ID syntax at byte {cursor}")
        entries.append(Entry(match[1].decode("ascii"), int(match[2]), int(match[3])))
        cursor = match.end()
    return validate_index(entries, rpk_size)


def elf_segments(data: bytes) -> list[tuple[int, int, int]]:
    if len(data) < 52 or data[:6] != b"\x7fELF\x01\x01":
        raise FormatError("Expected little-endian ELF32")
    phoff = struct.unpack_from("<I", data, 28)[0]
    entsize, count = struct.unpack_from("<HH", data, 42)
    if entsize < 32 or phoff + entsize * count > len(data):
        raise FormatError("Invalid ELF program headers")
    result = []
    for i in range(count):
        typ, off, va, _, size, *_ = struct.unpack_from("<8I", data, phoff + entsize * i)
        if typ == 1:
            if off + size > len(data):
                raise FormatError("ELF load segment out of bounds")
            result.append((off, va, size))
    return result


def _retail_entries(bank):
    from install_rpk_assets import ELF_TABLE_OFFSET
    return [Entry(name, offset // SECTOR, size, ELF_TABLE_OFFSET + ordinal * 12)
            for ordinal, (offset, size, name) in enumerate(bank.members)]


def read_retail_index(elf: bytes, rpk_size: int) -> list[Entry]:
    """Use the authenticated retail table for products already bound to this ELF."""
    from install_rpk_assets import InstalledRpk
    entries = _retail_entries(InstalledRpk(elf))
    last = entries[-1]
    if last.offset + last.size > rpk_size:
        raise FormatError("Retail resource table exceeds its archive")
    return entries


def read_elf_index(data: bytes, rpk_size: int, expected: list[Entry] | None = None) -> list[Entry]:
    """Find pointer/relative-sector/byte-size triples, not fixed retail offsets.

    With RPK.ID, require exactly one complete matching table. Without it, use a
    unique longest contiguous candidate; this is discovery, not a universal ABI.
    """
    segments = elf_segments(data)
    names = {}
    for match in re.finditer(rb"[A-Za-z0-9_./-]+\x00", data):
        raw = match[0][:-1]
        if b"/" not in raw:
            continue
        name = raw.decode("ascii")
        try:
            safe_name(name)
        except FormatError:
            continue
        for off, va, size in segments:
            if off <= match.start() < off + size:
                names[va + match.start() - off] = name
    valid = {}
    for off in range(0, len(data) - 11, 4):
        ptr, sector, size = struct.unpack_from("<3I", data, off)
        if ptr in names and size > 0 and sector * SECTOR + size <= rpk_size:
            valid[off] = Entry(names[ptr], sector, size, off)
    if expected is not None:
        matches = []
        first = expected[0]
        for off, entry in valid.items():
            if (entry.name, entry.sector, entry.size) != (first.name, first.sector, first.size):
                continue
            run = [valid.get(off + 12 * i) for i in range(len(expected))]
            if all(a is not None and (a.name, a.sector, a.size) == (b.name, b.sector, b.size)
                   for a, b in zip(run, expected)):
                matches.append(run)
        if len(matches) != 1:
            raise FormatError(f"RPK.ID/ELF index mismatch or ambiguity ({len(matches)} matches)")
        return validate_index(matches[0], rpk_size)
    runs = []
    for off in sorted(valid):
        if off - 12 in valid:
            continue
        run = []
        cursor = off
        while cursor in valid:
            run.append(valid[cursor])
            cursor += 12
        if len(run) >= 2:
            try:
                runs.append(validate_index(run, rpk_size))
            except FormatError:
                pass
    if not runs:
        raise FormatError("No plausible ELF resource table")
    longest = max(map(len, runs))
    winners = [r for r in runs if len(r) == longest]
    if len(winners) != 1:
        raise FormatError("Ambiguous ELF resource table")
    return winners[0]


def read_fp_index(elf: bytes, table_offset: int, count: int, pack_size: int) -> list[Entry]:
    """FP tables live in this build's ELF too; caller supplies evidenced bounds."""
    segments = elf_segments(elf)
    if table_offset < 0 or count < 1 or table_offset + count * 12 > len(elf):
        raise FormatError("FP table outside ELF")
    entries = []
    for index in range(count):
        off = table_offset + index * 12
        ptr, sector, size = struct.unpack_from("<3I", elf, off)
        string_off = next((o + ptr - va for o, va, n in segments if va <= ptr < va + n), None)
        if string_off is None:
            raise FormatError("FP name pointer outside ELF load segment")
        segment_remaining = next(n - (ptr - va) for o, va, n in segments if va <= ptr < va + n)
        end = elf.find(b"\0", string_off, string_off + min(260, segment_remaining))
        if end < 0:
            raise FormatError("Unterminated FP member name")
        try:
            name = elf[string_off:end].decode("ascii")
        except UnicodeDecodeError as exc:
            raise FormatError("Non-ASCII FP member name") from exc
        entries.append(Entry(name, sector, size, off))
    return validate_index(entries, pack_size)


def decompress_lzr(data: bytes, maximum_size: int = 128 * 1024 * 1024) -> bytes:
    return _decode_lzr(data, maximum_size, error_type=FormatError)


@dataclass(frozen=True)
class TextRecord:
    key: str
    kind: str
    length_offset: int
    text_offset: int
    end_offset: int
    raw: bytes
    padding: bytes
    metadata: tuple[int, ...]

    @property
    def text(self) -> str:
        return self.raw[:-1].decode("cp932", errors="strict")


@dataclass(frozen=True)
class Evd:
    raw: bytes
    records: tuple[TextRecord, ...]
    command_blocks: tuple[bytes, bytes]


def _u32(data: bytes, cursor: int) -> int:
    if cursor < 0 or cursor + 4 > len(data):
        raise FormatError(f"Truncated word at {cursor:#x}")
    return struct.unpack_from("<I", data, cursor)[0]


def parse_evd(data: bytes) -> Evd:
    count = _u32(data, 0)
    if count > max(0, len(data) - 4) // 28:
        raise FormatError("Impossible dialogue count")
    cursor = 4
    records = []

    def read_text(key: str, kind: str, length_offset: int, text_offset: int,
                  metadata: tuple[int, ...]) -> int:
        length = _u32(data, length_offset)
        # Both retail loaders advance to the NEXT word, even on exact multiples.
        # Choice source: 0x195fc0..0x195fd8 (positive NUL-inclusive byte length).
        padded = (length // 4 + 1) * 4
        end = text_offset + padded
        if length < 1 or end > len(data):
            raise FormatError(f"Invalid text length for {key}")
        raw = data[text_offset:text_offset + length]
        if raw[-1] != 0 or b"\0" in raw[:-1]:
            raise FormatError(f"Invalid text terminator for {key}")
        try:
            raw[:-1].decode("cp932", errors="strict")
        except UnicodeDecodeError as exc:
            raise FormatError(f"Unsupported CP932 text in {key}: {exc}") from exc
        records.append(TextRecord(key, kind, length_offset, text_offset, end,
                                  raw, data[text_offset + length:end], metadata))
        return end

    for index in range(count):
        if cursor + 24 > len(data):
            raise FormatError("Truncated dialogue header")
        header = struct.unpack_from("<6I", data, cursor)
        cursor = read_text(f"dialogue/{index}", "dialogue", cursor + 20, cursor + 24, header[:5])
    blocks = []
    for _ in range(2):
        words = _u32(data, cursor)
        cursor += 4
        end = cursor + words * 4
        if end > len(data):
            raise FormatError("Command block overrun")
        blocks.append(data[cursor:end])
        cursor = end
    groups = _u32(data, cursor)
    cursor += 4
    if groups > (len(data) - cursor) // 4:
        raise FormatError("Impossible choice-group count")
    for group in range(groups):
        count = _u32(data, cursor)
        cursor += 4
        if count > (len(data) - cursor) // 8:
            raise FormatError("Impossible choice count")
        for index in range(count):
            cursor = read_text(f"choice/{group}/{index}", "choice", cursor, cursor + 4, (group, index))
    if cursor != len(data):
        raise FormatError(f"Unsupported EVD trailing bytes: {len(data) - cursor}")
    return Evd(data, tuple(records), tuple(blocks))


def rebuild_evd(evd: Evd, replacements: dict[str, bytes] | None = None) -> bytes:
    """Untouched raw strings, headers, padding and opcode streams are exact."""
    replacements = replacements or {}
    if replacements.keys() - {r.key for r in evd.records}:
        raise FormatError("Unknown EVD record replacement")
    output = bytearray()
    cursor = 0
    for row in evd.records:
        value = replacements.get(row.key, row.raw)
        if not value or value[-1] != 0 or b"\0" in value[:-1]:
            raise FormatError(f"Replacement must have exactly one terminating NUL: {row.key}")
        output.extend(evd.raw[cursor:row.length_offset])
        output.extend(struct.pack("<I", len(value)))
        output.extend(evd.raw[row.length_offset + 4:row.text_offset])
        output.extend(value)
        if value == row.raw:
            output.extend(row.padding)
        else:
            count = 4 - len(value) % 4
            output.extend(b"\0" * count)
        cursor = row.end_offset
    output.extend(evd.raw[cursor:])
    rebuilt = bytes(output)
    reread = parse_evd(rebuilt)
    if reread.command_blocks != evd.command_blocks:
        raise FormatError("Opcode streams changed")
    if [(r.key, r.metadata) for r in reread.records] != [(r.key, r.metadata) for r in evd.records]:
        raise FormatError("Record identity or header changed")
    return rebuilt


def text_segments(text: str) -> list[dict]:
    """Protect ASCII code-point runs BEFORE any NFKC normalization.

    We know the byte spans, not every engine tag's semantics. Hymmnos runs,
    unfamiliar controls and adjacent controls are deliberately indivisible.
    ASCII-valued trail bytes inside a two-byte CP932 character are NOT tags.
    """
    result = []
    for part in re.split(r"([\x01-\x7f]+)", text):
        if not part:
            continue
        if all(ord(c) < 128 for c in part):
            result.append({"kind": "opaque_ascii", "hex": part.encode("ascii").hex()})
        else:
            result.append({"kind": "text", "text": part})
    return result


def validate_segments(source: list[dict], target: list[dict]) -> list[dict]:
    if not isinstance(target, list):
        raise FormatError("Target segments must be a list")
    opaque = []
    cleaned = []
    for segment in target:
        if not isinstance(segment, dict):
            raise FormatError("Segment must be an object")
        if segment.get("kind") == "text" and set(segment) == {"kind", "text"}:
            text = segment["text"]
            if not isinstance(text, str) or any(ord(c) < 32 or 0x7f <= ord(c) < 0xa0 for c in text):
                raise FormatError("Control characters are forbidden in translated text")
            # Reject lone UTF-16 surrogates even in JSON escaped input.
            try:
                text.encode("utf-8", errors="strict")
            except UnicodeEncodeError as exc:
                raise FormatError("Invalid Unicode target") from exc
            cleaned.append(dict(segment))
        elif segment.get("kind") == "opaque_ascii" and set(segment) == {"kind", "hex"}:
            try:
                value = bytes.fromhex(segment["hex"])
            except (TypeError, ValueError) as exc:
                raise FormatError("Invalid protected ASCII bytes") from exc
            if not value or any(b == 0 or b >= 128 for b in value):
                raise FormatError("Invalid protected ASCII bytes")
            canonical = {"kind": "opaque_ascii", "hex": value.hex()}
            opaque.append(canonical)
            cleaned.append(canonical)
        else:
            raise FormatError("Unknown segment schema")
    if opaque != [s for s in source if s["kind"] == "opaque_ascii"]:
        raise FormatError("Protected ASCII runs changed, reordered, added or removed")
    return cleaned


def source_binding(serial, elf, archive_sha256, entries):
    canonical_index = [[e.name, e.sector, e.size] for e in entries]
    return {
        "serial": serial,
        "elf_sha256": digest(elf),
        "rpk_sha256": archive_sha256,
        "index_sha256": digest(json.dumps(canonical_index, separators=(",", ":")).encode("ascii")),
    }


class Source:
    def __init__(self, root: Path, elf_only: bool = False):
        self.root = root.resolve()
        self.rpk = self.root / "RPK.BIN"
        executables = sorted(p for p in self.root.iterdir()
                             if re.fullmatch(r"SL[A-Z][A-Z]_\d{3}\.\d{2}", p.name))
        if len(executables) != 1:
            raise FormatError("Expected exactly one serial-named ELF at source root")
        self.executable = executables[0]
        elf = self.executable.read_bytes()
        size = self.rpk.stat().st_size
        id_path = self.root / "RPK.ID"
        id_bytes = id_path.read_bytes() if id_path.is_file() and not elf_only else None
        expected = read_id(id_bytes, size) if id_bytes is not None else None
        self.entries = read_elf_index(elf, size, expected)
        self.binding = source_binding(self.executable.name, elf, file_digest(self.rpk), self.entries)
        self.id_sha256 = digest(id_bytes) if id_bytes is not None else None

    def read(self, entry: Entry) -> bytes:
        with self.rpk.open("rb") as stream:
            stream.seek(entry.offset)
            value = stream.read(entry.size)
        if len(value) != entry.size:
            raise FormatError(f"Truncated resource: {entry.name}")
        return value

    def events(self):
        for entry in self.entries:
            if entry.name.lower().endswith(".evd"):
                yield entry, parse_evd(self.read(entry))

    def asset_catalog(self, *, profile=None, prefixes=()) -> dict:
        """General assets alongside the existing text-only translation catalog."""
        import asset_registry
        return asset_registry.catalog(self, profile=profile, prefixes=prefixes)

    def catalog(self) -> dict:
        resources = []
        records = []
        for entry, evd in self.events():
            sha = digest(evd.raw)
            resources.append({"name": entry.name, "sha256": sha, "size": entry.size,
                              "sector": entry.sector, "records": len(evd.records),
                              "command_sha256": [digest(b) for b in evd.command_blocks]})
            for row in evd.records:
                records.append({
                    "id": f"{entry.name}:{row.key}", "resource": entry.name,
                    "record": row.key, "kind": row.kind,
                    "resource_sha256": sha, "source_sha256": digest(row.raw),
                    "header_words": list(row.metadata), "text_offset": row.text_offset,
                    "raw_hex": row.raw.hex(), "source_text": row.text,
                    "display_nfkc": unicodedata.normalize("NFKC", row.text),
                    "segments": text_segments(row.text),
                })
        return {"format": CATALOG_FORMAT, "binding": self.binding,
                "resources": resources, "records": records,
                "excluded": ["ELF embedded strings", "image text", "font mapping", "VM opcode semantics"]}


class InstalledSource(Source):
    '''Use the verified named files from native PLAYER without extracting a disc.'''

    def __init__(self, root: Path):
        import install_rpk_assets as installed
        from asset_filesystem import directory_fd, regular_at

        self.root = root.absolute()
        self.executable = self.root / "boot.elf"
        self.asset_root = self.root / installed.PHYSICAL_PATH
        game = directory_fd(self.root)
        try:
            with regular_at(game, "boot.elf") as stream:
                elf = stream.read(installed.ELF_BYTES + 1)
        finally:
            os.close(game)
        try:
            bank = installed.InstalledRpk(elf)
        except ValueError as exc:
            raise FormatError("Installed boot.elf does not match the Japanese retail source") from exc
        receipt = installed.validate_directory(self.asset_root, bank)
        self.entries = _retail_entries(bank)
        self.id_sha256 = None
        self.binding = source_binding("SLPS_256.04", elf, receipt["archive_sha256"], self.entries)
        self.file_hashes = {item["path"]: item["sha256"] for item in receipt["files"]}

    def read(self, entry: Entry) -> bytes:
        from asset_filesystem import directory_fd, regular_at

        root = directory_fd(self.asset_root)
        try:
            with regular_at(root, entry.name) as stream:
                value = stream.read(entry.size + 1)
        finally:
            os.close(root)
        if len(value) != entry.size or digest(value) != self.file_hashes[entry.name]:
            raise FormatError(f"Installed resource changed after source validation: {entry.name}")
        return value


def compile_overlay(catalog: dict, overlay: dict) -> dict:
    if overlay.get("format") != OVERLAY_FORMAT or overlay.get("binding") != catalog["binding"]:
        raise FormatError("Overlay format or source-build binding drift")
    if not isinstance(overlay.get("targets"), dict):
        raise FormatError("Overlay targets must be a map keyed by source record ID")
    originals = {row["id"]: row for row in catalog["records"]}
    compiled = {}
    for key, target in overlay["targets"].items():
        if key not in originals:
            raise FormatError(f"Unknown source record: {key}")
        row = originals[key]
        if not isinstance(target, dict) or set(target) != {"source_sha256", "segments"}:
            raise FormatError(f"Invalid target schema: {key}")
        if target["source_sha256"] != row["source_sha256"]:
            raise FormatError(f"Source-text drift: {key}")
        segments = validate_segments(row["segments"], target["segments"])
        compiled[key] = {"resource": row["resource"], "record": row["record"],
                         "resource_sha256": row["resource_sha256"],
                         "source_sha256": row["source_sha256"], "segments": segments}
    return {"format": OVERLAY_FORMAT, "binding": catalog["binding"], "targets": compiled,
            "consumer": "native-Unicode-renderer-required", "font_verified": False}


def binary_targets(catalog: dict, compiled: dict) -> dict[str, dict[str, bytes]]:
    """Restricted EVD experiment: no new glyph repertoire or guessed code maps.

    Native Unicode overlays are unrestricted; console-byte output admits only
    characters already present as text in this exact source catalog.
    """
    known = {c for row in catalog["records"] for seg in row["segments"]
             if seg["kind"] == "text" for c in seg["text"]}
    original = {row["id"]: row for row in catalog["records"]}
    result = {}
    for key, value in compiled["targets"].items():
        row = original[key]
        if value["segments"] == row["segments"]:
            encoded = bytes.fromhex(row["raw_hex"])
        else:
            parts = []
            for seg in value["segments"]:
                if seg["kind"] == "opaque_ascii":
                    parts.append(bytes.fromhex(seg["hex"]))
                else:
                    if set(seg["text"]) - known:
                        raise FormatError(f"Unverified new glyphs in {key}; use native overlay, not EVD output")
                    parts.append(seg["text"].encode("cp932", errors="strict"))
            encoded = b"".join(parts) + b"\0"
        result.setdefault(row["resource"], {})[row["record"]] = encoded
    return result


def compare_catalogs(left: dict, right: dict) -> dict:
    """Source-bound structural candidates, never semantic translation approval.

    Require identical VM bytes. Equal dialogue-header sequences admit ordinal
    candidates (including duplicate headers). In changed sequences, propose
    only metadata unique on BOTH sides; leave all ambiguous rows unresolved.
    Choices are paired only if their complete group/index shape is identical.
    """
    if left.get("format") != CATALOG_FORMAT or right.get("format") != CATALOG_FORMAT:
        raise FormatError("Unsupported comparison catalogs")
    lres = {r["name"]: r for r in left["resources"]}
    rres = {r["name"]: r for r in right["resources"]}
    def group(catalog):
        result = {}
        for row in catalog["records"]:
            result.setdefault(row["resource"], []).append(row)
        return result
    lg, rg = group(left), group(right)
    candidates = []
    unresolved = []
    counts = {"shared_resources": len(lres.keys() & rres.keys()), "identical_command_resources": 0,
              "identical_dialogue_sequences": 0, "dialogue_candidates": 0, "choice_candidates": 0}
    def pair(a, b, method):
        candidates.append({"left_id": a["id"], "right_id": b["id"],
                           "left_source_sha256": a["source_sha256"],
                           "right_source_sha256": b["source_sha256"], "method": method})
        counts[a["kind"] + "_candidates"] += 1
    for name in sorted(lres):
        lr = lg.get(name, [])
        if name not in rres:
            unresolved.extend({"left_id": a["id"], "reason": "resource_missing"} for a in lr)
            continue
        if "command_sha256" not in lres[name] or "command_sha256" not in rres[name]:
            raise FormatError("Comparison requires catalogs with command block hashes")
        if lres[name]["command_sha256"] != rres[name]["command_sha256"]:
            unresolved.extend({"left_id": a["id"], "reason": "command_stream_changed"} for a in lr)
            continue
        counts["identical_command_resources"] += 1
        rr = rg.get(name, [])
        for kind in ("dialogue", "choice"):
            aa = [a for a in lr if a["kind"] == kind]
            bb = [b for b in rr if b["kind"] == kind]
            seq_a = [a["header_words"] for a in aa]
            seq_b = [b["header_words"] for b in bb]
            if seq_a == seq_b:
                if kind == "dialogue":
                    counts["identical_dialogue_sequences"] += 1
                for a, b in zip(aa, bb):
                    pair(a, b, "identical_header_sequence")
                continue
            for a in aa:
                matches = [b for b in bb if b["header_words"] == a["header_words"]]
                own_count = sum(x["header_words"] == a["header_words"] for x in aa)
                if kind == "dialogue" and len(matches) == own_count == 1:
                    pair(a, matches[0], "unique_header_both_sides")
                else:
                    unresolved.append({"left_id": a["id"], "reason": "ambiguous_or_changed_header"})
    paired_right = {c["right_id"] for c in candidates}
    return {"format": "artonelico-structural-correspondence-v1", "left_binding": left["binding"],
            "right_binding": right["binding"], "status": "candidates-not-semantic-approval",
            "counts": counts, "candidates": candidates, "unresolved_left": unresolved,
            "unpaired_right_ids": [r["id"] for r in right["records"] if r["id"] not in paired_right]}


def decode_json(data: bytes):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise FormatError(f"Duplicate JSON key: {key}")
            result[key] = value
        return result
    return json.loads(data.decode("utf-8"), object_pairs_hook=unique)


def load_json(path: Path):
    return decode_json(path.read_bytes())


def new_output(path: Path, source: Path | None = None) -> Path:
    path = path.resolve()
    project = Path(__file__).resolve().parents[1]
    if path.is_relative_to(project) or (source and path.is_relative_to(source.resolve())):
        raise FormatError("Generated game data must stay outside project source and read-only inputs")
    if path.exists():
        raise FormatError(f"Refusing to overwrite output: {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def save_json(path: Path, value: dict) -> None:
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, ensure_ascii=False, indent=2)
        stream.write("\n")


def extract_entries(source: Source, output: Path, suffix: str | None = ".evd", name: str | None = None) -> int:
    chosen = [e for e in source.entries if (name == e.name if name else suffix is None or e.name.endswith(suffix))]
    if not chosen:
        raise FormatError("No resources matched")
    output.mkdir(parents=True, exist_ok=False)
    for entry in chosen:
        target = output / safe_name(entry.name)
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.resolve().is_relative_to(output.resolve()):
            raise FormatError("Extraction path escaped output root")
        with target.open("xb") as stream:
            stream.write(source.read(entry))
    return len(chosen)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("index", "extract", "extract-fp", "catalog", "asset-catalog", "roundtrip", "validate-overlay", "rebuild-evd"):
        p = sub.add_parser(name)
        inputs = p.add_mutually_exclusive_group(required=True)
        inputs.add_argument("--root", type=Path, help="Read-only extracted disc root")
        if name in ("catalog", "validate-overlay"):
            inputs.add_argument("--installed-game-data", type=Path,
                                help="Native PLAYER game-data with boot.elf and assets/rpk (Linux/WSL)")
        p.add_argument("--out", type=Path, required=True)
        p.add_argument("--elf-only", action="store_true", help="Discover index without RPK.ID")
        if name == "asset-catalog":
            p.add_argument("--profile", type=Path, help="Reviewed source profile for nested FP tables")
            p.add_argument("--prefix", action="append", default=[], help="Read only matching resource paths")
        if name == "extract-fp":
            p.add_argument("--name", required=True, help="Parent FP resource name")
            p.add_argument("--table-offset", required=True, type=lambda v: int(v, 0))
            p.add_argument("--count", required=True, type=int)
            p.add_argument("--decompress", action="store_true")
        if name in ("validate-overlay", "rebuild-evd"):
            p.add_argument("--overlay", type=Path, required=True)
        if name == "extract":
            p.add_argument("--suffix", default=".evd")
            p.add_argument("--name")
            p.add_argument("--all", action="store_true")
    p = sub.add_parser("compare")
    p.add_argument("--left", type=Path, required=True)
    p.add_argument("--right", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p = sub.add_parser("overlay-template")
    p.add_argument("--catalog", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        installed = getattr(args, "installed_game_data", None)
        out = new_output(args.out, installed or getattr(args, "root", None))
        if args.command == "compare":
            comparison = compare_catalogs(load_json(args.left), load_json(args.right))
            save_json(out, comparison)
            print(json.dumps({**comparison["counts"], "unresolved_left": len(comparison["unresolved_left"]),
                              "unpaired_right": len(comparison["unpaired_right_ids"]), "output": str(out)}))
            return 0
        if args.command == "overlay-template":
            catalog = load_json(args.catalog)
            if catalog.get("format") != CATALOG_FORMAT:
                raise FormatError("Unsupported source catalog")
            save_json(out, {"format": OVERLAY_FORMAT, "binding": catalog["binding"], "targets": {}})
            print(json.dumps({"output": str(out), "targets": 0}))
            return 0
        source = InstalledSource(installed) if installed is not None else Source(args.root, args.elf_only)
        if args.command == "index":
            save_json(out, {"binding": source.binding, "id_sha256": source.id_sha256,
                            "entries": [vars(e) for e in source.entries]})
            print(json.dumps({"entries": len(source.entries), "output": str(out)}))
        elif args.command == "extract":
            count = extract_entries(source, out, None if args.all else args.suffix, args.name)
            print(json.dumps({"extracted": count, "output": str(out)}))
        elif args.command == "extract-fp":
            parent = next((e for e in source.entries if e.name == args.name), None)
            if parent is None:
                raise FormatError("FP parent resource not found")
            pack = source.read(parent)
            members = read_fp_index(source.executable.read_bytes(), args.table_offset, args.count, len(pack))
            payloads = []
            for member in members:
                payload = pack[member.offset:member.offset + member.size]
                name = member.name
                if args.decompress:
                    payload = decompress_lzr(payload)
                    name = name.removesuffix(".lzr")
                payloads.append((name, payload))
            out.mkdir(parents=True, exist_ok=False)
            for name, payload in payloads:
                target = out / safe_name(name)
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as stream:
                    stream.write(payload)
            print(json.dumps({"fp_members": len(payloads), "decompressed": args.decompress, "output": str(out)}))
        elif args.command == "asset-catalog":
            import resource_profile
            profile = resource_profile.load_profile(args.profile) if args.profile else None
            result = source.asset_catalog(profile=profile, prefixes=args.prefix)
            save_json(out, result)
            print(json.dumps({"assets": len(result["assets"]), "output": str(out)}))
        elif args.command == "catalog":
            catalog = source.catalog()
            save_json(out, catalog)
            print(json.dumps({"resources": len(catalog["resources"]), "records": len(catalog["records"]), "output": str(out)}))
        elif args.command == "roundtrip":
            files = texts = dialogue = choice = 0
            corpus = hashlib.sha256()
            for entry, evd in source.events():
                rebuilt = rebuild_evd(evd)
                if rebuilt != evd.raw:
                    raise FormatError(f"Non-identical no-op rebuild: {entry.name}")
                files += 1
                texts += len(evd.records)
                dialogue += sum(r.kind == "dialogue" for r in evd.records)
                choice += sum(r.kind == "choice" for r in evd.records)
                corpus.update(entry.name.encode("ascii") + b"\0" + bytes.fromhex(digest(rebuilt)))
            receipt = {"binding": source.binding, "evd_files": files, "records": texts,
                       "dialogue": dialogue, "choice": choice, "all_byte_identical": True,
                       "evd_corpus_sha256": corpus.hexdigest()}
            save_json(out, receipt)
            print(json.dumps(receipt))
        else:
            catalog = source.catalog()
            compiled = compile_overlay(catalog, load_json(args.overlay))
            if args.command == "validate-overlay":
                save_json(out, compiled)
                print(json.dumps({"validated_targets": len(compiled["targets"]), "font_verified": False, "output": str(out)}))
            else:
                replacements = binary_targets(catalog, compiled)
                # Validate/encode the complete overlay before creating any output.
                payloads = [(entry.name, rebuild_evd(evd, replacements[entry.name]))
                            for entry, evd in source.events() if entry.name in replacements]
                out.mkdir(parents=True, exist_ok=False)
                for name, payload in payloads:
                    target = out / safe_name(name)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(payload)
                print(json.dumps({"rebuilt_evd": len(payloads), "output": str(out), "rpk_repacked": False}))
        return 0
    except (FormatError, OSError, UnicodeError, json.JSONDecodeError, struct.error) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
