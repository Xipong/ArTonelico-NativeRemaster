"""Execute pinned type25/cap/fill AOT packet producers, no GPU or game build."""
from shop_packet_sources import TESTS, compile_and_run, packet_units, section


def test_wide_list_packets(wide_stage):
    _, elf, raw, projected = packet_units()
    sprites = projected['unit_0005.cpp'].decode()
    parts = (
        ('caps', sprites, 0x1147e8, 0x114a28),
        ('fill', sprites, 0x114ccc, 0x114f44),
        ('strip', raw['unit_0008.cpp'].decode(), 0x123bd8, 0x123f40),
    )
    bodies = ''.join(f'void {name}(Cpu &c,unsigned depth){{\n{section(unit, lo, hi)}}}\n'
                     for name, unit, lo, hi in parts)
    source = (TESTS / 'wide_list_packets.cpp').read_text()
    compile_and_run(source.replace('// PRODUCERS', bodies), elf)
