"""Enum-indexed source guards must retain their exact producer order.

The menu-keyboard observer looks up PCs by value; battle/recipe index by Seam.
An unrelated hook inserted at their front silently changes every producer.
"""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1]
CONTRACT = {
    'battle': [
        ('command_enter', 0x1d04c8, 0x27bdffa0),
        ('command_ready', 0x1d0698, 0xdfb00010),
        ('command_return', 0x1d07f0, 0x0260102d),
        ('draw_begin', 0x2ba528, 0x27bdff90),
        ('draw_end', 0x2ba8b8, 0xdfb10028),
        ('icon_enter', 0x2ba288, 0x27bdfd80),
        ('primitive_drawn', 0x12d134, 0xdfb00010),
        ('label_drawn', 0x2ba510, 0xdfb00000),
        ('before_selector', 0x2b9df4, 0x0c047a0c),
        ('target_enter', 0x1d12e4, 0x27bdffd0),
        ('target_return', 0x1d15c8, 0xdfb00000),
        ('target_ready', 0x1d149c, 0xdfb00000),
        ('target_draw_begin', 0x1ced54, 0x27bdff40),
        ('target_draw_end', 0x1cf648, 0xdfb00070),
        ('body_enter', 0x1d573c, 0x27bdffa0),
        ('body_renderer', 0x1db800, 0x27bdffe0),
        ('body_drawn', 0x128728, 0x25ce0001),
        ('before_target_selector', 0x1e2704, 0x27bdfff0),
        ('actor_reset', 0x1d5104, 0x27bdfff0),
        ('before_ring_navigation', 0x2b9da8, 0xde0f0430),
    ],
    'recipe': [
        ('allocation_ready', 0x317488, 0x0c0c5caf),
        ('recipe_enter', 0x312ec8, 0x27bdffe0),
        ('recipe_return', 0x313558, 0x01c0102d),
        ('allocation_retire', 0x317490, 0x0040882d),
        ('list_begin', 0x142338, 0x27bdffb0),
        ('row_rendered', 0x117e68, 0x1000045e),
        ('list_rendered', 0x142704, 0xdfb00000),
        ('before_mapping', 0x3132e8, 0x000f7840),
    ],
}

def source_pairs(source, owner):
    body = source.split('void Coordinator::'+owner+'_observe(', 1)[1]
    array = body.split('constexpr std::uint32_t sites[][2]=', 1)[1].split(';', 1)[0]
    return [(int(pc,16),int(word,16)) for pc,word in re.findall(r'\{(0x[0-9a-f]+),(0x[0-9a-f]+)\}', array)]

def test_all_enum_indexed_producer_contracts():
    for tree in ('native', 'upstream/runtime/runtime/src'):
        source=(ROOT/tree/'at1_desktop_pointer.cpp').read_text()
        for owner, rows in CONTRACT.items():
            header=(ROOT/'native'/('at1_'+owner+'_pointer.hpp')).read_text()
            names=[v.strip() for v in re.search(r'enum class Seam\s*\{([^}]+)',header).group(1).split(',')]
            assert names == [row[0] for row in rows]
            assert source_pairs(source, owner) == [(row[1],row[2]) for row in rows]

def test_unrelated_menu_hook_cannot_shift_producers():
    source=(ROOT/'native/at1_desktop_pointer.cpp').read_text()
    poisoned=source.replace('constexpr std::uint32_t sites[][2]={', 'constexpr std::uint32_t sites[][2]={{0x2d6bdc,0x27bded60},')
    for owner, rows in CONTRACT.items():
        assert source_pairs(poisoned, owner) != [(row[1],row[2]) for row in rows]
