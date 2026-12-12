"""Byte-only LZR decoder. No paths, catalog, cache or native resource identity."""
import re
import struct


_literal_groups = re.compile(b"\x00+")
# Each control byte describes up to four tokens, most significant pair first.
_modes = tuple(tuple((control >> shift) & 3 for shift in (6, 4, 2, 0))
               for control in range(256))


def decompress_lzr(data: bytes, maximum_size: int = 128 * 1024 * 1024, *, error_type=ValueError) -> bytes:
    if len(data) < 16 or data[:4] != b"LZR\0":
        raise error_type("Expected LZR NUL header")
    bits, payload_size, output_size = struct.unpack_from("<3I", data, 4)
    flag_size = (bits + 7) // 8
    if bits % 2 or output_size > maximum_size or 16 + flag_size + payload_size != len(data):
        raise error_type("Invalid or oversized LZR lengths")
    flag_end = 16 + flag_size
    flags = 16
    cursor = flag_end
    output = bytearray()
    tokens = bits // 2
    try:
        while tokens:
            control = data[flags]
            if control == 0:
                end = _literal_groups.match(data, flags, flag_end).end()
                count = min(tokens, (end - flags) * 4)
                if cursor + count > len(data) or count > output_size - len(output):
                    raise error_type("Invalid LZR literal extent")
                output.extend(memoryview(data)[cursor:cursor + count])
                flags = end
                cursor += count
                tokens -= count
                continue
            flags += 1
            modes = _modes[control]
            if tokens < 4:
                modes = modes[:tokens]
            tokens -= len(modes)
            for mode in modes:
                first = data[cursor]
                cursor += 1
                if mode == 0:
                    output.append(first)
                elif mode == 1:
                    end = cursor + first
                    if end > len(data):
                        raise error_type("Truncated LZR literal run")
                    output.extend(data[cursor:end])
                    cursor = end
                elif mode == 2:
                    output.extend(bytes((data[cursor],)) * first)
                    cursor += 1
                else:
                    second = data[cursor]
                    cursor += 1
                    distance, count = (first << 4) | (second >> 4), second & 15
                    start = len(output) - distance
                    if not distance or start < 0:
                        raise error_type("Invalid LZR back-reference")
                    # Slicing stops at the current end. An overlapping copy
                    # repeats that suffix, including a possible partial period.
                    chunk = output[start:start + count]
                    if count > distance:
                        chunk = (chunk * ((count + distance - 1) // distance))[:count]
                    output.extend(chunk)
                if len(output) > output_size:
                    raise error_type("LZR output overrun")
    except IndexError:
        raise error_type("Truncated LZR token") from None
    if len(output) != output_size or cursor != len(data):
        raise error_type("LZR output/payload length mismatch")
    return bytes(output)
