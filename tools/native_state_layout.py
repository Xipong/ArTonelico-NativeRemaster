"""Read-only v11/v12 machine-state layout preflight, NOT native load validation.

Source contract: runtime/src/system.cpp::machine_state, ps2/state.hpp and
ps2/cpu.hpp; v12 prefix: native/at1_native_resources.cpp::Session::state.
The pinned nine-font metadata below comes from the exact kBlobSha256 package.
No tag search, unknown-version fallback, package IO, or machine-state mutation.
The native reader still owns package readiness and all later subsystem checks.
"""
from __future__ import annotations

import struct
from typing import BinaryIO, NamedTuple

RAM_SIZE = 32 * 1024 * 1024
SCRATCHPAD_SIZE = 16384
CPU_SIZE = 1456
CPU_PC_OFFSET = 548
RESOURCE_SLOTS = 64
RESOURCE_ROW = struct.Struct('<6I')
RESOURCE_PREFIX_SIZE = 8 + 4 + 64 + RESOURCE_SLOTS * RESOURCE_ROW.size
RESOURCE_BLOB_SHA256 = 'b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071'
# Ordinals and terminating NUL lengths are package-bound, not guessed RAM strings.
RESOURCE_NAME_SIZES = (25, 25, 26, 26, 26, 26, 26, 23, 23)


class Layout(NamedTuple):
    version: int
    cpu_offset: int
    ram_offset: int
    frame_offset: int
    frame: int
    cpu_pc: int
    resource_active: bool
    resource_pending_count: int

    def metadata(self) -> dict:
        return dict(state_version=self.version, cpu_size=CPU_SIZE,
                    cpu_offset=self.cpu_offset, ram_offset=self.ram_offset,
                    frame_offset=self.frame_offset,
                    resource_active=self.resource_active,
                    resource_pending_count=self.resource_pending_count,
                    resource_package_sha256=RESOURCE_BLOB_SHA256 if self.resource_active else None,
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
    if active not in (0, 1) or blob != (RESOURCE_BLOB_SHA256.encode('ascii') if active else bytes(64)):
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
    subsystem payloads. Reads only bounded header/CPU scalar/trailer bytes.
    """
    stream.seek(0)
    header = _exact(stream, 12)
    if header[:8] != b'PS2STATE':
        raise ValueError('not production PS2STATE')
    version = struct.unpack_from('<I', header, 8)[0]
    if version not in (11, 12):
        raise ValueError('only production state versions 11 and 12 supported')
    active, pending = _resource_prefix(stream) if version == 12 else (False, 0)
    if _exact(stream, 8) != b'ee\0\0\0\0\0\0':
        raise ValueError('production state section mismatch at ee')
    cpu_offset = stream.tell()
    ram_offset = cpu_offset + CPU_SIZE
    frame_offset = ram_offset + RAM_SIZE + SCRATCHPAD_SIZE + 16  # g_base + g_given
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
    return Layout(version, cpu_offset, ram_offset, frame_offset, frame, pc, active, pending)
