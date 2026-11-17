"""Byte-only LZR decoder. No paths, catalog, cache or native resource identity."""
import struct


def decompress_lzr(data: bytes, maximum_size: int = 128 * 1024 * 1024, *, error_type=ValueError) -> bytes:
    if len(data) < 16 or data[:4] != b"LZR\0":
        raise error_type("Expected LZR NUL header")
    bits, payload_size, output_size = struct.unpack_from("<3I", data, 4)
    flag_size = (bits + 7) // 8
    if bits % 2 or output_size > maximum_size or 16 + flag_size + payload_size != len(data):
        raise error_type("Invalid or oversized LZR lengths")
    flags = data[16:16 + flag_size]
    payload = data[16 + flag_size:]
    cursor = 0
    output = bytearray()

    def take(count):
        nonlocal cursor
        if cursor + count > len(payload):
            raise error_type("Truncated LZR token")
        value = payload[cursor:cursor + count]
        cursor += count
        return value

    for index in range(bits // 2):
        mode = (flags[index // 4] >> (6 - (index % 4) * 2)) & 3
        if mode == 0:
            output.extend(take(1))
        elif mode == 1:
            output.extend(take(take(1)[0]))
        elif mode == 2:
            count, value = take(2)
            output.extend(bytes([value]) * count)
        else:
            first, second = take(2)
            distance, count = (first << 4) | (second >> 4), second & 15
            if distance == 0 or distance > len(output):
                raise error_type("Invalid LZR back-reference")
            for _ in range(count):
                output.append(output[-distance])
        if len(output) > output_size:
            raise error_type("LZR output overrun")
    if len(output) != output_size or cursor != len(payload):
        raise error_type("LZR output/payload length mismatch")
    return bytes(output)
