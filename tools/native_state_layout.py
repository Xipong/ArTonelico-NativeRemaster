"""Machine-state layout preflight and isolated QA copies, NOT native load validation.

Source contract: core/runtime/src/ee/checkpoint.inl::machine_state, ps2/state.hpp and
ps2/cpu.hpp; native resource prefix: native/at1_native_resources.cpp::Session::state.
The pinned nine-font metadata below comes from kResourcePackage.blob_sha256.
No tag search, unknown-version fallback, package IO, or source-state mutation.
The native reader still owns package readiness and all later subsystem checks.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import struct
from typing import BinaryIO, NamedTuple
import zlib

CURRENT_STATE_VERSION = 73
PAGE = 4096
PAGE_HEADER = struct.Struct('<4I')
PROGRAM = (0x100000, 0x97a6b8)
PROGRAM_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
RAM_SIZE = 32 * 1024 * 1024
SCRATCHPAD_SIZE = 16384
CPU_SIZE = 1456
CPU_PC_OFFSET = 548
RESOURCE_SLOTS = 64
RESOURCE_ROW = struct.Struct('<6I')
RESOURCE_PREFIX_SIZE = 8 + 4 + 64 + RESOURCE_SLOTS * RESOURCE_ROW.size
RESOURCE_BLOB_SHA256 = 'b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071'
# Session hashes the ordered slots for every active package set. This
# diagnostic accepts the pinned primary package with both loose slots empty.
PRIMARY_BINDING = hashlib.sha256(RESOURCE_BLOB_SHA256.encode('ascii') + bytes(2 * 64)).hexdigest().encode('ascii')
# Ordinals and terminating NUL lengths are package-bound, not guessed RAM strings.
RESOURCE_NAME_SIZES = (25, 25, 26, 26, 26, 26, 26, 23, 23)


class Pages(NamedTuple):
    payload: int
    literals: int
    seed_at: int
    seed_size: int

    def read(self, stream: BinaryIO, address: int, size: int, *, game_data: Path | None = None) -> bytes:
        """Resolve just the requested EE bytes, including reads spanning page kinds."""
        if not (0 <= address <= RAM_SIZE and 0 <= size <= RAM_SIZE - address):
            raise ValueError('out of bounds state RAM read')
        result = bytearray(size)
        program = None
        pos = address
        while pos < address + size:
            index, within = divmod(pos, PAGE)
            count = min(PAGE - within, address + size - pos)
            dest = pos - address
            bit = 1 << index
            if self.literals & bit:
                stream.seek(self.payload + (self.literals & (bit - 1)).bit_count() * PAGE + within)
                result[dest:dest+count] = _exact(stream, count)
            elif self.seed_at <= pos < self.seed_at + self.seed_size:
                if program is None:
                    if game_data is None:
                        raise ValueError('this checkpoint range needs the installed --game-data')
                    from program_image import read_directory
                    program = read_directory(game_data)
                    if hashlib.sha256(program).hexdigest() != PROGRAM_SHA256:
                        raise ValueError('wrong checkpoint program initializer')
                offset = 0x1000 + pos - self.seed_at
                length = min(count, self.seed_at + self.seed_size - pos)
                result[dest:dest+length] = program[offset:offset+length]
            pos += count
        return bytes(result)


def _pages(stream: BinaryIO, extent: int) -> Pages:
    size, at, length, checksum = PAGE_HEADER.unpack(_exact(stream, PAGE_HEADER.size))
    if size != extent or ((at, length) != (0, 0) and (extent != RAM_SIZE or (at, length) != PROGRAM)):
        raise ValueError('checkpoint memory layout mismatch')
    count = extent // PAGE
    bits = _exact(stream, (count + 7) // 8)
    literals = int.from_bytes(bits, 'little')
    if literals >> count or checksum != zlib.crc32(bits):
        raise ValueError('checkpoint memory directory mismatch')
    result = Pages(stream.tell(), literals, at, length)
    stream.seek(result.payload + literals.bit_count() * PAGE)
    return result


class Layout(NamedTuple):
    version: int
    cpu_offset: int
    ram_offset: int
    frame_offset: int
    frame: int
    cpu_pc: int
    resource_active: bool
    resource_pending_count: int
    ram: Pages

    def metadata(self) -> dict:
        return dict(state_version=self.version, cpu_size=CPU_SIZE,
                    cpu_offset=self.cpu_offset, ram_offset=self.ram_offset,
                    frame_offset=self.frame_offset, ram_literal_pages=self.ram.literals.bit_count(),
                    resource_active=self.resource_active,
                    resource_pending_count=self.resource_pending_count,
                    resource_package_sha256=RESOURCE_BLOB_SHA256 if self.resource_active else None,
                    runtime_version_matches=self.version == CURRENT_STATE_VERSION,
                    resource_package_verified=False, native_load_validated=False,
                    validation_scope='header/resource-prefix structural preflight only; '
                                     'native reader owns full machine/package validation')


def _exact(stream: BinaryIO, count: int) -> bytes:
    data = stream.read(count)
    if len(data) != count:
        raise ValueError('truncated production state')
    return data


def _ram(address: int, size: int) -> bool:
    return 0 < address < RAM_SIZE and size <= RAM_SIZE - address


def _overlap(a: int, an: int, b: int, bn: int) -> bool:
    return a < b + bn and b < a + an


def _resource_prefix(stream: BinaryIO) -> tuple[bool, int]:
    prefix = _exact(stream, RESOURCE_PREFIX_SIZE)
    if prefix[:8] != b'at1res\0\0':
        raise ValueError('production state section mismatch at at1res')
    active = struct.unpack_from('<I', prefix, 8)[0]
    blob = prefix[12:76]
    if active not in (0, 1) or blob != (PRIMARY_BINDING if active else bytes(64)):
        raise ValueError('AT1RES state activation/package hash binding')
    frames = set()
    for frame, name, out, caller, ordinal, name_size in RESOURCE_ROW.iter_unpack(prefix[76:]):
        if not frame:
            if name or out or caller or ordinal or name_size:
                raise ValueError('AT1RES malformed empty pending state')
            continue
        # Mirror Session::state, except package_.ready(): this reader has no
        # package file and MUST NOT claim that native load can authenticate it.
        if (not active or ordinal >= len(RESOURCE_NAME_SIZES) or frame < 7888 or
                not _ram(frame - 7888, 8192) or frame & 15 or out & 3 or
                not _ram(out, 4) or name_size != RESOURCE_NAME_SIZES[ordinal] or
                not _ram(name, name_size) or _overlap(out, 4, frame - 7888, 8192) or
                _overlap(name, name_size, frame - 7888, 8192) or _overlap(name, name_size, out, 4)):
            raise ValueError('AT1RES malformed pending state')
        if frame in frames:
            raise ValueError('AT1RES duplicate pending state')
        frames.add(frame)
    return bool(active), len(frames)


def read_layout(stream: BinaryIO) -> Layout:
    """Inspect a seekable binary stream; offsets follow the versioned writer.

    Validate the fixed prefix and EE/frame/end envelope, not opaque later
    subsystem payloads. Walk both page directories without reading their payloads.
    """
    stream.seek(0)
    header = _exact(stream, 12)
    if header[:8] != b'PS2STATE':
        raise ValueError('not production PS2STATE')
    version = struct.unpack_from('<I', header, 8)[0]
    if version != CURRENT_STATE_VERSION:
        raise ValueError(f'PS2STATE v{version} is incompatible; expected v{CURRENT_STATE_VERSION}. '
                         'Load an in-game save from the memory card. If needed, open this snapshot '
                         'in its original build and save in-game first.')
    active, pending = _resource_prefix(stream)
    if _exact(stream, 8) != b'ee\0\0\0\0\0\0':
        raise ValueError('production state section mismatch at ee')
    cpu_offset = stream.tell()
    ram_offset = cpu_offset + CPU_SIZE
    stream.seek(ram_offset)
    ram = _pages(stream, RAM_SIZE)
    _pages(stream, SCRATCHPAD_SIZE)
    frame_offset = stream.tell() + 16  # g_base + g_given
    stream.seek(0, 2)
    # g_frames + g_iop_synced must not overlap the final section tag.
    if stream.tell() < frame_offset + 16 + 8:
        raise ValueError('truncated production state EE/frame envelope')
    stream.seek(-8, 2)
    if _exact(stream, 8) != b'end\0\0\0\0\0':
        raise ValueError('incomplete production state end tag')
    stream.seek(cpu_offset + CPU_PC_OFFSET)
    pc = struct.unpack('<I', _exact(stream, 4))[0]
    stream.seek(frame_offset)
    frame = struct.unpack('<Q', _exact(stream, 8))[0]
    return Layout(version, cpu_offset, ram_offset, frame_offset, frame, pc, active, pending, ram)


def prepare_qa_resume(state: Path, source_card: Path, run: Path, stop_frame: int) -> dict:
    """Copy an explicitly selected QA checkpoint/card; never launch against sources.

    Versioned header/resource-prefix preflight only. The native reader still
    validates the verified package and full machine state.
    --frames remains the runtime's absolute stopping frame, not a duration.
    """
    state, source_card = state.resolve(strict=True), source_card.resolve(strict=True)
    if not state.is_file() or not source_card.is_file() or state == source_card or not source_card.stat().st_size:
        raise ValueError('explicit distinct QA state and nonempty QA card required')
    with state.open('rb') as f:
        layout = read_layout(f)
    loaded_frame = layout.frame
    if stop_frame <= loaded_frame:
        raise ValueError('absolute --frames must exceed checkpoint frame')
    targets = (run/'resume.state', run/'card.ps2', run/'resume.state.ps2')
    if any(p.exists() or p.is_symlink() for p in targets):
        raise ValueError('fresh owned resume targets required; refusing overwrite')
    def copy(source: Path, target: Path) -> str:
        before = source.stat(); digest = hashlib.sha256()
        with source.open('rb') as inp, target.open('xb') as out:
            for chunk in iter(lambda: inp.read(1024*1024), b''):
                out.write(chunk); digest.update(chunk)
        after = source.stat()
        if (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns) != (after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns):
            raise ValueError('QA source changed while copying')
        return digest.hexdigest()
    state_sha = copy(state, targets[0])
    with targets[0].open('rb') as f:
        if read_layout(f) != layout:
            raise ValueError('QA checkpoint changed after preflight')
    card_sha = copy(source_card, targets[1])
    if copy(targets[1], targets[2]) != card_sha:
        raise ValueError('QA checkpoint card sidecar copy mismatch')
    return {'scope':'explicit QA copies only; native reader owns full validation',
            **layout.metadata(),
            'source_state':str(state),'source_card':str(source_card),
            'state_sha256':state_sha,'card_sha256':card_sha,
            'loaded_frame':loaded_frame,'absolute_stop_frame':stop_frame,
            'planned_advance_frames':stop_frame-loaded_frame,'owned_state':str(targets[0]),
            'owned_card':str(targets[1]),'source_paths_passed_to_runtime':False}
