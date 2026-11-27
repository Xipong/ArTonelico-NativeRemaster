#!/usr/bin/env python3
"""Snapshot/apply exact JP-retail inline AOT seams into a FRESH owned directory.

Source observations and scene side clipping stay disabled until cold-boot bind.
Projection instructions run unchanged; the native renderer owns aspect correction. The pinned encounter
draw preparation is native in both aspects, independent of the frame session.
Compose AFTER instrument_text_units.py; every unrelated byte/guard is preserved.
No ELF, runtime, SDK or input source is ever written. Review the snapshot first.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
# Exact file-backed PT_LOAD witnesses, shared with the proven projection core.
WORDS = {
    0x1cf5f0: 0x0c049551, 0x125560: 0x0c04957d, 0x1255fc: 0x0c049470,
    0x1cf5f4: 0x02c0202d, 0x125564: 0x0200282d, 0x125600: 0x0000302d,
    0x18bb5c: 0x0c04957d, 0x18bb60: 0x0220282d,
    0x1251c0: 0x27bdffa0, 0x1251c8: 0xffb10018, 0x125604: 0xdfbf0000,
    0x125458: 0x0c049595, 0x12550c: 0x0c049595, 0x125974: 0x0c046418,
    0x119074: 0x0c0458ec, 0x1163ec: 0x0c045962,
    0x120590: 0xfdaf0048, 0x1205c0: 0xfdae0058,
    0x1209c8: 0xfdf10048, 0x1209d0: 0xfdf00058,
    0x3424b0: 0x46007e86, 0x3424b4: 0, 0x3424b8: 0, 0x3424bc: 0x4613ad43,
    0x3424c0: 0, 0x3424c4: 0, 0x3424c8: 0x4613a503, 0x3424d0: 0x0c0d07da,
    0x1a24e4: 0xc62000e8, 0x1a24e8: 0x3c0e00a8, 0x1a24ec: 0x25ce8814,
    0x1a24f0: 0xc5c10000, 0x1a24f4: 0x46010002, 0x1a24f8: 0xe6800090,
    0x1a24fc: 0xc62000e8, 0x1a2500: 0x46010002,
    0xa77b70: 0x3f800000, 0xa77b74: 0x44800000, 0xa77b78: 0xc3a00000,
    0xa77b7c: 0xc4800000, 0xa78814: 0x44800000, 0xa78818: 0xc4800000,
    0x10f784: 0xfdae0008, 0x10f7bc: 0xfdae0008,
    0x114490: 0xae5e00a8, 0x1146ec: 0xfdaf0030, 0x11471c: 0xfdaf0040,
    0x1149ac: 0xfdae0030, 0x114a00: 0xfdae0040,
    0x115c58: 0xfd6e0030, 0x115c8c: 0xfd6e0040,
    0x1cf408: 0x02c0202d, 0x1cf40c: 0x0c0bd626, 0x1cf414: 0x0c0c1704,
    0x1cf48c: 0x3c05000c, 0x1cf498: 0x0c0ae44d, 0x1cf4a0: 0x3c05000d,
    0x11a110: 0xfe6e0048, 0x11a1b0: 0xfe710058,
    0x114e98: 0xfd8e0030, 0x114f14: 0xfd8e0040,
    0x120c90: 0xfdf10048, 0x120c98: 0xfdf00058,
    0x131e28: 0xfd8e0048, 0x131ed8: 0xfd8e0058,
    0x1329b4: 0x7dcf0010, 0x1329c8: 0x7dcf0010,
    0x14d548: 0x0280202d, 0x14d54c: 0x0c044611, 0x14d550: 0x0200282d,
    0x14d554: 0x0c041a53, 0x14d558: 0x0280202d,
    0x1cad48: 0x0c072ae2, 0x1cad50: 0x822f005a, 0x1cad98: 0x240f0064,
    0x1cadac: 0x0c04d51d, 0x1cadb0: 0x03a0282d, 0x1cadb4: 0x3c050043,
    0x1cadf4: 0x240d0082, 0x1cae34: 0xa4af0034,
    0x1cae50: 0x0c046418, 0x1cae54: 0x0240202d, 0xa78bc0: 0x40888888,
}
# Disjoint from dialogue-pointer's 000F/0010: compose in either order.
COMPOSITION_UNITS = {
    'unit_0003.cpp': '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
    'unit_0005.cpp': '54a7949da91f9bf48d99fa5b0fcc4754b7656c11ed64c233ce1283999ef01c69',
    'unit_0006.cpp': '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934',
    'unit_0008.cpp': 'a83d52803315076f17d341923b2a6d2c9a44f2e7b81ad9cfee3adc287c77bbdc',
    'unit_000C.cpp': '2b998140d4d3a91928c6cd25d1731558f7feaa15f116411f0733ab5b2d60cd68',
    'unit_0013.cpp': '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2',
    'unit_0014.cpp': '0caf6b81a85f1db6e42d12d6c127fb5c06af2602ecb4899441ed2b2f459a8a61',
    'unit_0032.cpp': '6d832a62aaf209d4814ca47c027e851bb5065b77597118d7773bfa38e75229d5',
}
# Exact unmodified actor sprite producer/projector units. The native predicate
# replaces only the X-only rejection in three caller branches; it never edits
# the source projector or its return register.
VISIBILITY_UNITS = {
    'unit_0009.cpp': '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818',
    'unit_000A.cpp': '8d528cccc6833abaae878ccb6eeadb0a86068796f5fef5a7930f662890de675b',
}
VISIBILITY_SITES = ((0x127e40, 'unit_0009.cpp'), (0x128144, 'unit_000A.cpp'),
                    (0x1284f8, 'unit_000A.cpp'))
# Complete predecessor units, including call/entry ownership and packet-bank
# allocation. The dot unit is pinned before adding its separate observation.
SCENE_CLIP_UNITS = {
    'unit_0015.cpp': 'dae468eb77a96afc69a7fd1f94ef6b7c83f111a2dc71bf317f309e62f72ad304',
    'unit_0016.cpp': '6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af',
    'unit_0090.cpp': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
    'unit_0001.cpp': '06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883',
    'unit_0003.cpp': COMPOSITION_UNITS['unit_0003.cpp'],
    'unit_0037.cpp': 'c38d595c157d2da945a30fccd6aa1144b95d3313b3d2f19e318032c1be9e837d',
}
SCENE_CLIP_OWNER = 'unit_0015.cpp'
Q38_UNIT_PINS = {
    'unit_0016.cpp': SCENE_CLIP_UNITS['unit_0016.cpp'],
    'unit_0017.cpp': 'a45c3b39d4a3aef0d102bc0c763441f6d98a65f914a0147b7521bb05b469c599',
    'unit_0018.cpp': 'f2ccf6590ec6eee1fbdaeafbf409add7e93518990d2cc64007bc2558c4bc5def',
}
Q38_STEPS = {
    'unit_0018.cpp': ((0x160f0c,'Begin'),(0x160fb8,'Item'),(0x161094,'End')),
    'unit_0016.cpp': ((0x15bdc8,'W'),),
    'unit_0017.cpp': ((0x15c000,'Gate'),(0x15c328,'Exit')),
}
DECOR_QUAD_UNITS = {n: digest for n, digest in SCENE_CLIP_UNITS.items() if n != 'unit_0090.cpp'}
DECOR_QUAD_BRANCH = ('L_001573E8:\n    c.budget -= 2;\n'
                     '    { const bool t = c.r[2].d[0] != 0ull; set32(c.r[15], 0u + 320u);'
                     '  if (t) { goto L_001575FC; } }\n')
# Exact result of the UNMODIFIED fastboot helper on the pinned unit above.
# Do not strip arbitrary prior hooks or let a caller snapshot bless new bytes.
# Since fastboot refuses widescreen's new 0013, order text -> fastboot -> wide.
FASTBOOT_0013_SHA256 = '959f371e560fb8feb4b1bbd700c65dcc567cef3686c0b1ce259551d5ac5467bb'
SESSION = 'ps2::at1_widescreen::session()'
DECOR_QUAD_ADMISSION = f'(depth > kMaxDepth - 2u ? c.r[2].d[0] != 0ull : !{SESSION}.native_decor_quad_visible(c))'
BACKDROP_TAG_STORE = ('    ld128((c.r[15].w[0] - 18048u) & ~15u, c.r[15]);\n'
                      '    st128((c.r[14].w[0] + 8u) & ~15u, c.r[15]);\n')
BACKDROP_TAG_SOURCE = f'{SESSION}.native_backdrop_tag(c, c.r[15])'
PORTRAIT_UNIT_PINS = {
    'unit_0004.cpp': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    'unit_0022.cpp': 'a764467ae2c984cc1df9c307f988659a8adb01e2fabd93575d1dd4673d8b0b88',
    'unit_0033.cpp': 'd36526c68f08a6fa264dcddd356117d9a25625274070050664c96ffd548d078b',
}
PORTRAIT_INVOKE_UNIT = 'unit_0009.cpp' # shared with actor visibility, one complete raw pin
PORTRAIT_INVOKE_SITES = ((0x1251c0, 'begin_portrait'), (0x125604, 'finish_portrait'))
BATTLE_BURST_OWNER = 'unit_0033.cpp' # already fully pinned by PORTRAIT_UNIT_PINS
BATTLE_BURST_SITES = ((0x1cf408, 'begin_burst_fills'), (0x1cf414, 'end_burst_fills'),
                      (0x1cf48c, 'begin_party_cards'), (0x1cf4a0, 'end_party_cards'))
BATTLE_HUD_INCLUDE = '#include "at1_battle_hud.hpp"\n'
BATTLE_BURST_STORE = '    ps2::at1_battle_hud::record_burst_fill(c);\n'
BATTLE_SPRITE_STORES = {
    0x115c8c: BATTLE_BURST_STORE,
    0x114a00: '    ps2::at1_battle_hud::record_party_sprite(c,false);\n',
    0x114f14: '    ps2::at1_battle_hud::record_party_sprite(c,true);\n',
}
# Store PC, unit, enclosing function interval, packet base/offset, value wrapper.
VALUE_SITES = (
    (0x1149ac, '0005', 0x1147e8, 0x114a28, 13, 48, 'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'),
    (0x114a00, '0005', 0x1147e8, 0x114a28, 13, 64, 'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'),
    (0x114e98, '0005', 0x114ccc, 0x114f44, 12, 48, 'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'),
    (0x114f14, '0005', 0x114ccc, 0x114f44, 12, 64, 'party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'),
    (0x115c58, '0005', 0x115a28, 0x115cbc, 11, 48, 'party_panel_xyz(c, c.r[16].w[0], c.r[14].d[0])'),
    (0x115c8c, '0005', 0x115a28, 0x115cbc, 11, 64, 'party_panel_xyz(c, c.r[16].w[0], c.r[14].d[0])'),
    (0x11a110, '0006', 0x119a94, 0x11a22c, 19, 72, 'party_number_xyz(c, c.r[14].d[0])'),
    (0x131e28, '000C', 0x131c2c, 0x131f14, 12, 72, 'text_xyz(c.r[14].d[0])'),
    (0x131ed8, '000C', 0x131c2c, 0x131f14, 12, 88, 'text_xyz(c.r[14].d[0])'),
)
TILED_SITES = ((0x120c90, 17, 72), (0x120c98, 16, 88))
# Type-11 party-status middle strips, in the same authenticated 0008 unit.
# The already hooked last strip is at TILED_SITES; corners use VALUE_SITES.
BATTLE_HUD_TILES = ((0x120590, '00120570', '00120620', 13, 15, 72),
                    (0x1205c0, '00120570', '00120620', 13, 14, 88),
                    (0x1209c8, '001209B8', '001209E8', 15, 17, 72),
                    (0x1209d0, '001209B8', '001209E8', 15, 16, 88))
FALLBACK_SITES = ((0x1329b4, 18), (0x1329c8, 19))
MOVIE_ANCHOR = 'L_0014D554:\n    c.budget -= 2;\n'
MOVIE_CALL = f'    {SESSION}.movie_packet();\n'
MODEL_VISIBILITY_OLD = ('    if (c.r[2].d[0] != 0ull) { c.r[16].d[0] = '
                        'ld64((c.r[29].w[0]));  goto L_0014FD20; }\n')
MODEL_VISIBILITY_NEW = MODEL_VISIBILITY_OLD.replace(
    'c.r[2].d[0] != 0ull)', f'!{SESSION}.native_model_visible(c, 0x0014FCECu))')
SORTED_MODEL_UNIT = 'unit_0014.cpp'
SORTED_MODEL_TAG = 'ps2::at1_widescreen::Patch::sorted_model_tag'
SORTED_MODEL_INSERT = (
    '    set32(c.r[15], ld32((c.r[14].w[0] + 108u)));\n'
    '    c.budget -= 3;\n'
    '    if (c.r[15].d[0] != 0ull) { set32(c.r[17], c.r[17].w[0] + 1u);  goto L_001503A0; }\n'
    '    set32(c.r[15], ld32((c.r[14].w[0] + 512u)));\n'
    '    c.budget -= 3;\n'
    '    if (c.r[15].d[0] == 0ull) { set32(c.r[17], c.r[17].w[0] + 1u);  goto L_001503A0; }\n'
    '    set32(c.r[15], c.r[17].w[0] << 3);\n'
    '    set32(c.r[15], c.r[15].w[0] + c.r[23].w[0]);\n'
    '    set32(c.r[14], c.r[17].w[0] + 1u);\n'
    '    st32((c.r[15].w[0] + 4u), c.r[14].w[0]);\n'
    '    set32(c.r[15], ld32((c.r[13].w[0])));\n'
    '    c.f[0] = ld32((c.r[15].w[0] + 124u));\n')
SORTED_MODEL_INSERT_NATIVE = (
    '    {\n' + SORTED_MODEL_INSERT
    .replace('    c.budget -= 3;\n', '    c.budget -= 3;\n'
             f'    const auto native_admission = {SESSION}.sorted_model_admission(c);\n'
             '    const auto native_depth = native_admission.native_depth;\n', 1)
    .replace('if (c.r[15].d[0] != 0ull)', 'if (native_admission.reject)')
    .replace('c.r[14].w[0]);\n', f'c.r[14].w[0] | (native_depth ? {SORTED_MODEL_TAG} : 0u));\n')
    .replace('c.f[0] = ld32', 'c.f[0] = native_depth ? native_depth : ld32')
    + '    }\n')
SORTED_MODEL_DRAW = ('    c.budget -= 2;\n'
                     '    if (c.r[15].d[0] == 0ull) { set32(c.r[16], ld32((c.r[16].w[0])));'
                     '  goto L_00150410; }\n')
SORTED_MODEL_CHANGES = {
    '00150118': ('    c.r[17].d[0] = 0ull + 0ull;\n',
                 f'    {SESSION}.begin_sorted_models(c);\n    c.r[17].d[0] = 0ull + 0ull;\n'),
    '00150194': ('    c.budget -= 2;\n',
                 f'    {SESSION}.observe_sorted_model(c);\n    c.budget -= 2;\n'),
    '001502B0': ('    c.r[15].d[0] = 0ull | 32768ull;\n',
                 f'    {SESSION}.seal_sorted_models(c);\n    c.r[15].d[0] = 0ull | 32768ull;\n'),
    '00150304': (SORTED_MODEL_INSERT, SORTED_MODEL_INSERT_NATIVE),
    '001503B8': (SORTED_MODEL_DRAW, SORTED_MODEL_DRAW.replace(
        'c.r[15].d[0] == 0ull', f'c.r[15].d[0] == 0ull || ((c.r[15].w[0] & {SORTED_MODEL_TAG}) && '
        f'!{SESSION}.draw_sorted_model(c))')),
}
for start, skip in (('00150438', '00150488'), ('001504F4', '00150544')):
    old = SORTED_MODEL_DRAW.replace('00150410', skip)
    SORTED_MODEL_CHANGES[start] = (old, old.replace(
        'c.r[15].d[0] == 0ull', f'c.r[15].d[0] == 0ull || (c.r[15].w[0] & {SORTED_MODEL_TAG})'))
GAUGE_UNIT = 'unit_0032.cpp'
GAUGE_TINT_LABEL = 'L_0011660C:\n'
GAUGE_TINT_CALL = f'    if ({SESSION}.prepare_encounter_tint(c)) goto L_00116668;\n'
GAUGE_PACKET_LABEL = 'L_00114914:\n'
GAUGE_PACKET_CALL = f'    if ({SESSION}.emit_encounter_packet_tail(c)) goto L_00114A04;\n'
GAUGE_TYPE0_LABEL = 'L_00118B58:\n'
GAUGE_TYPE0_TARGET = 'L_AT1_ENCOUNTER_TYPE0_CALL:\n'
GAUGE_TYPE0_CALL = f'    if ({SESSION}.prepare_encounter_type0(c)) goto {GAUGE_TYPE0_TARGET.strip().removesuffix(":")};\n'
GAUGE_TYPE0_CALL_ANCHOR = ('    set32(c.r[8], c.r[30].w[0] + c.r[8].w[0]);\n'
                          '    c.budget -= 5;\n')
# Start label, the original call's return PC, and the call's budget (including
# its delay slot). Keep that jal and its continuation, remove only data prep.
GAUGE_SPANS = ((0x1cad50, 0x1cadb4, 4, 'prepare_tint'),
               (0x1cadb4, 0x1cae58, 18, 'prepare_fill'))
GAUGE_INCLUDE = '#include "at1_encounter_gauge.hpp"\n#include "at1_widescreen.hpp"\n'
GAUGE_PREPARED_SOURCE = (
    '    { ps2::at1_encounter_gauge::PreparedDraw draw;\n'
    '      const bool prepared = ps2::at1_encounter_gauge::capture_prepared_draw_before_call(c, draw);\n'
    f'      {SESSION}.bind_prepared_encounter(c, prepared ? &draw : nullptr, depth < kMaxDepth - 8u); }}\n'
)
GAUGE_FINISH_SOURCE = f'    {SESSION}.finish_prepared_encounter(c);\n'
ADAPTER_SOURCES = ('native/at1_ui_coordinates.hpp', 'native/at1_widescreen.hpp', 'native/at1_widescreen.cpp',
                   'native/at1_ui_layout_data.hpp', 'native/at1_hud_layout.hpp',
                   'native/at1_model_visibility.hpp', 'native/at1_model_visibility_sources.hpp',
                   'native/at1_hud_packets.hpp', 'native/at1_window_ui.hpp', 'native/at1_native_ui.hpp',
                   'native/at1_battle_hud.hpp',
                   'native/at1_encounter_gauge.hpp', 'native/at1_encounter_gauge.cpp',
                   'native/at1_authored_hud.hpp', 'native/at1_encounter_hud.hpp', 'native/at1_encounter_hud_assets.hpp',
                   'native/at1_encounter_hud_qa.hpp',
                   'upstream/runtime/runtime/include/at1_q38_source.hpp',
                   'upstream/runtime/runtime/include/at1_backdrop.hpp')

INCLUDE = '#include "at1_widescreen.hpp"\n'
CALL_3D = '    ps2::at1_widescreen::session().observe_projection_3d(c);\n'
CALL_2D = '    ps2::at1_widescreen::session().observe_projection_2d(c);\n'
DIV_1 = '    c.f[21] = fp::ee::div(c.fcr31, c.f[21], c.f[19]);\n'
DIV_2 = '    c.f[20] = fp::ee::div(c.fcr31, c.f[20], c.f[19]);\n'
ANCHOR_3D = ('    c.f[24] = c.f[13];\n'
             '    c.f[23] = c.f[14];\n'
             '    c.f[26] = c.f[15];\n' + DIV_1 + DIV_2 +
             '    st64((c.r[29].w[0] + 80u), c.r[31].d[0]);\n'
             '    c.budget -= 34;\n')
PREFIX_2D = ('    c.r[18].d[0] = c.r[20].d[0] + 0ull;\n'
             '    c.f[0] = ld32((c.r[17].w[0] + 232u));\n')
SIX_2D = ('    c.r[14].sd[0] = static_cast<std::int32_t>(0x00A80000u);\n'
          '    set32(c.r[14], c.r[14].w[0] - 30700u);\n'
          '    c.f[1] = ld32((c.r[14].w[0]));\n'
          '    c.f[0] = fp::ee::mul(c.fcr31, c.f[0], c.f[1]);\n'
          '    st32((c.r[20].w[0] + 144u), c.f[0]);\n'
          '    c.f[0] = ld32((c.r[17].w[0] + 232u));\n')
TAIL_2D = ('    c.f[0] = fp::ee::mul(c.fcr31, c.f[0], c.f[1]);\n'
           '    st32((c.r[20].w[0] + 164u), c.f[0]);\n'
           '    c.f[0] = ld32((c.r[17].w[0] + 232u));\n'
           '    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);\n'
           '    set32(c.r[15], c.r[15].w[0] - 30696u);\n'
           '    c.f[1] = ld32((c.r[15].w[0]));\n'
           '    c.f[0] = fp::ee::mul(c.fcr31, c.f[0], c.f[1]);\n'
           '    st32((c.r[20].w[0] + 184u), c.f[0]);\n')
RECEIPT_NAME = 'at1-widescreen-instrumentation.json'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def plain_path(path):
    """Reject symlinks in the whole supplied path, including missing-output parents."""
    path = Path(path).absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError('symlink path refused: ' + str(path))
    return path


def read_inputs(folder):
    folder = plain_path(folder)
    if not folder.is_dir():
        raise ValueError('input must be a real generated directory')
    files = {}
    for path in sorted(folder.iterdir()):
        if path.is_symlink() or not path.is_file():
            raise ValueError('generated input symlink/subdirectory refused')
        if path.stat().st_size > 16 << 20:
            raise ValueError('generated file size bound')
        files[path.name] = path.read_bytes()
        if len(files) > 4096:
            raise ValueError('generated file count bound')
    if 'units.hpp' not in files or not any(re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) for n in files):
        raise ValueError('missing generated units.hpp/unit sources')
    return files


def elf_binding(elf):
    data = plain_path(elf).read_bytes()
    if len(data) != ELF_SIZE or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    # Do not generalize VMA-0xff000 to another ELF, segment, or BSS.
    phoff = struct.unpack_from('<I', data, 28)[0]
    if struct.unpack_from('<6I', data, phoff) != (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834):
        raise ValueError('ELF PT_LOAD mapping drift')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc - 0xff000)[0] != word:
            raise ValueError(f'hook source instruction drift: {pc:08X}')
    return {'sha256': sha(data), 'size': len(data),
            'words': {f'{pc:08X}': f'{word:08X}' for pc, word in sorted(WORDS.items())}}


def sites(files):
    texts = {n: b.decode('utf-8', errors='strict') for n, b in files.items() if n.endswith(('.cpp', '.hpp'))}
    if RECEIPT_NAME in files or any('at1_widescreen' in text for text in texts.values()):
        raise ValueError('input already widescreen-instrumented')

    def region(owner, start, end):
        for label in (start, end):
            hits = [(n, m) for n, text in texts.items()
                    for m in re.finditer(r'^' + re.escape(label) + r':\n', text, re.M)]
            if len(hits) != 1:
                raise ValueError('missing/duplicate hook label: ' + label)
            if hits[0][0] != owner:
                raise ValueError('unknown hook label owner: ' + label)
        text = texts[owner]
        begin = text.index(start + ':\n') + len(start + ':\n')
        finish = text.index(end + ':\n')
        body = text[begin:finish]
        if finish < begin or re.search(r'^L_[0-9A-F]+:', body, re.M):
            raise ValueError('unknown hook basic-block boundaries: ' + start)
        if not text.startswith('#include "units.hpp"\n') and not text.startswith('#include "at1_text_overlay.hpp"\n#include "units.hpp"\n'):
            raise ValueError('unknown generated include preamble: ' + owner)
        return body

    body3 = region('unit_0090.cpp', 'L_00342450', 'L_003424D8')
    body2 = region('unit_0028.cpp', 'L_001A24E0', 'L_001A2558')
    if body3.count(ANCHOR_3D) != 1 or sum(t.count(ANCHOR_3D) for t in texts.values()) != 1:
        raise ValueError('unknown/duplicate 3D hook statement witness')
    if not body2.startswith(PREFIX_2D + SIX_2D + TAIL_2D):
        raise ValueError('unknown 2D six-word/continuation statement witness')
    if sum(t.count(PREFIX_2D + SIX_2D + TAIL_2D) for t in texts.values()) != 1:
        raise ValueError('duplicate 2D hook statement witness')
    hooks = {
        '003424C0': {'unit': 'unit_0090.cpp', 'label': 'L_00342450',
                     'kind': 'read-only scene observation',
                     'after': '003424BC', 'before': '003424C8', 'statement_sha256': sha(ANCHOR_3D.encode())},
        '001A2520': {'unit': 'unit_0028.cpp', 'label': 'L_001A24E0',
                     'kind': 'read-only scene observation', 'after': '001A251C',
                     'original_instructions_preserved': True,
                     'statement_sha256': sha((PREFIX_2D + SIX_2D + TAIL_2D).encode())},
    }

    _, composition = composition_transform(files, apply=False)
    for owner, digest in PORTRAIT_UNIT_PINS.items():
        if owner not in files or sha(files[owner]) != digest:
            raise ValueError('pinned portrait producer drift: ' + owner)
    for owner, digest in VISIBILITY_UNITS.items():
        if owner not in files or sha(files[owner]) != digest:
            raise ValueError('pinned native visibility unit drift: ' + owner)
        visibility_transform(files[owner].decode(), owner)
    visibility = {f'{pc:08X}': {'unit': owner, 'kind': 'native actor horizontal visibility',
                  'source_projector_unchanged': True} for pc, owner in VISIBILITY_SITES}
    portrait = {f'{pc:08X}': {'unit': PORTRAIT_INVOKE_UNIT, 'kind': method,
                'original_instructions_preserved': True} for pc, method in PORTRAIT_INVOKE_SITES}
    battle_burst_invocation(files[BATTLE_BURST_OWNER])
    burst = {f'{pc:08X}': {'unit': BATTLE_BURST_OWNER, 'kind': method,
             'original_instructions_preserved': True} for pc, method in BATTLE_BURST_SITES}
    _, scene_clip = scene_clip_transform(files)
    _, q38 = q38_transform(files)
    return dict(hooks, **composition, **visibility, **portrait, **scene_clip, **q38, **burst)


def battle_burst_invocation(raw):
    if sha(raw) != PORTRAIT_UNIT_PINS[BATTLE_BURST_OWNER]:
        raise ValueError('pinned battle Burst invocation drift')
    text = raw.decode()
    for pc, method in BATTLE_BURST_SITES:
        label = f'L_{pc:08X}:\n'
        if text.count(label) != 1:
            raise ValueError('battle Burst invocation boundary drift: ' + method)
        text = text.replace(label, label + f'    ps2::at1_battle_hud::{method}(c);\n', 1)
    return BATTLE_HUD_INCLUDE + text


def battle_burst_original(current):
    if not current.startswith(BATTLE_HUD_INCLUDE):
        raise ValueError('missing battle Burst invocation prefix')
    raw = current[len(BATTLE_HUD_INCLUDE):]
    for pc, method in BATTLE_BURST_SITES:
        label = f'L_{pc:08X}:\n'
        raw = raw.replace(label + f'    ps2::at1_battle_hud::{method}(c);\n', label, 1)
    if battle_burst_invocation(raw.encode()) != current:
        raise ValueError('pinned complete battle Burst invocation drift')
    return raw


def q38_transform(files):
    """Observe original kind0 inputs and exit; no control-flow or guest-write replacement."""
    transformed, hooks = {}, {}
    for owner, steps in Q38_STEPS.items():
        if owner not in files or sha(files[owner]) != Q38_UNIT_PINS[owner]:
            raise ValueError('pinned Q38 AOT unit drift: ' + owner)
        source = files[owner].decode()
        for pc, step in steps:
            label = f'L_{pc:08X}:\n'
            if source.count(label) != 1:
                raise ValueError('Q38 AOT boundary drift: ' + label)
            at = source.index(label) + len(label)
            if step == 'W':
                end = source.index('\nL_', at)
                body = source[at:end]
                divide = '    vu::div(c.vu0, c.vu0.vf[0].w[3], c.vu0.vf[5].w[3]);\n'
                if body.count(divide) != 1:
                    raise ValueError('Q38 original W divide drift')
                at += body.index(divide)
            emit = f'    {SESSION}.observe_q38(c, ps2::at1_widescreen::Patch::Q38Step::{step});\n'
            source = source[:at] + emit + source[at:]
            hooks[f'{pc:08X}'] = {'unit': owner, 'kind': 'read-only Q38 source ' + step,
                                  'original_instructions_preserved': True}
        transformed[owner] = (INCLUDE + source).encode()
    return transformed, hooks


def decor_quad_transform(files, emit=None):
    """Resolve the original writer branch using the shared early aperture."""
    for unit, digest in DECOR_QUAD_UNITS.items():
        if unit not in files or sha(files[unit]) != digest:
            raise ValueError('pinned scene decor quad unit drift: ' + unit)
    emit = files[SCENE_CLIP_OWNER] if emit is None else emit
    source = emit.decode()
    if source.count(DECOR_QUAD_BRANCH) != 1:
        raise ValueError('scene decor quad branch drift')
    replacement = DECOR_QUAD_BRANCH.replace('c.r[2].d[0] != 0ull;', DECOR_QUAD_ADMISSION + ';')
    lo, hi = (source.index(f'L_{pc:08X}:\n') for pc in (0x157500, 0x157584))
    writer = source[lo:hi]
    if writer.count(BACKDROP_TAG_STORE) != 1:
        raise ValueError('scene backdrop fan tag store drift')
    decorated = BACKDROP_TAG_STORE.replace(
        'st128((c.r[14].w[0] + 8u) & ~15u, c.r[15]);',
        f'st128((c.r[14].w[0] + 8u) & ~15u, {BACKDROP_TAG_SOURCE});')
    source = source[:lo] + writer.replace(BACKDROP_TAG_STORE, decorated, 1) + source[hi:]
    return source.replace(DECOR_QUAD_BRANCH, replacement, 1).encode(), {
        '00157500': {'unit': SCENE_CLIP_OWNER, 'kind': 'wide panorama fan side policy',
                     'units': DECOR_QUAD_UNITS, 'original_packet_length_preserved': True},
        '001573E8': {'unit': SCENE_CLIP_OWNER, 'kind': 'native decorative quad horizontal visibility',
                     'units': DECOR_QUAD_UNITS, 'source_projector_unchanged': True,
                     'original_packet_writer': '001573F0'}}


# The bounded clip may consume the last EE cycles. Its authentic original
# projection label is a valid machine continuation; register that label in
# the pinned AOT dispatch table if the stock generator did not need an entry.
# This runs only after the complete predecessor unit SHA was checked.
SCENE_CLIP_PROJECTION_PC = 0x157AA8
SCENE_CLIP_BUDGET_YIELD = (
    '        if (c.budget < 0 && preempt(c)) { c.pc = 0x00157AA8u | kUnwind; return; }\n'
)


def scene_clip_projection_entry(source, register=False):
    """Return (source, entry ID); preserve every original slot and case."""
    label = f'L_{SCENE_CLIP_PROJECTION_PC:08X}'
    table = re.search(r'const std::uint16_t entries_0015\[4096\] = \{(.*?)\n\};', source, re.S)
    cases = re.findall(r'^    case (\d+)u: goto (L_[0-9A-F]+);$', source, re.M)
    values = list(re.finditer(r'\d+', table.group(1))) if table else []
    ids = [int(m.group()) for m in values]
    case_ids = [int(i) for i, _ in cases]
    # A whole pinned unit supplies the generated table/switch and unique
    # original projection label. Require a one-to-one table/case mapping.
    base = 0x100000 + 0x15 * 0x4000
    slot = (SCENE_CLIP_PROJECTION_PC - base) // 4
    if (source.count(label + ':\n') != 1 or len(ids) != 4096 or
            len(case_ids) != len(set(case_ids)) or
            sorted(i for i in ids if i) != sorted(case_ids) or
            any(not base <= int(target[2:],16) < base+0x4000 or (int(target[2:],16)-base)%4 or
                ids[(int(target[2:],16)-base)//4] != int(i) for i, target in cases)):
        raise ValueError('scene clip projection dispatch drift')
    entry = ids[slot]
    target_cases = [int(i) for i, target in cases if target == label]
    if entry:
        if target_cases != [entry]:
            raise ValueError('scene clip projection entry mismatch')
        return source, entry
    if target_cases or not register:
        raise ValueError('scene clip projection entry absent')
    entry = max(ids) + 1
    if entry > 65535:
        raise ValueError('scene clip projection entry overflow')
    start, end = (table.start(1)+values[slot].start(), table.start(1)+values[slot].end())
    source = source[:start]+str(entry)+source[end:]
    anchor = '    default: bad_entry(c, 0x00154000u); return;\n'
    if source.count(anchor) != 1:
        raise ValueError('scene clip projection switch drift')
    source = source.replace(anchor, f'    case {entry}u: goto {label};\n'+anchor, 1)
    return scene_clip_projection_entry(source)


def scene_clip_transform(files):
    """Compose the authenticated pre-clip owner and decor visibility seam."""
    for unit, digest in SCENE_CLIP_UNITS.items():
        if unit not in files or sha(files[unit]) != digest:
            raise ValueError('pinned scene side clip unit drift: ' + unit)
    emit, clip, dot = (files[n].decode() for n in (SCENE_CLIP_OWNER, 'unit_0016.cpp', 'unit_0090.cpp'))

    def label(pc):
        return f'L_{pc:08X}:\n'

    def body(unit, lo, hi):
        a, b = unit.index(label(lo)), unit.index(label(hi))
        return unit[a:b]

    def replay(source, name, callee=None, calls=0):
        source = re.sub(r'\b([ls][dt](?:32|64|128))\(', r'stage.\1(', source)
        source = re.sub(r'if \(c\.budget < 0 && preempt\(c\)\) \{ c\.pc = [^;]+; return; \}',
                        'if (c.budget < 0) return false;', source)
        if callee:
            source, found = re.subn(
                r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = \w+; return; \}',
                f'if (!{callee}(c, stage)) return false;', source)
            if found != calls:
                raise ValueError('scene clip replay call roster drift')
        source = source.replace('[[unlikely]] return;', '[[unlikely]] return false;')
        source = source.replace('c.pc = t; return;', 'c.pc = t; return true;')
        if any(item in source for item in ('depth', 'preempt', 'return;', 'unit_')):
            raise ValueError('scene clip replay escapes bounded original statements')
        # Only internal gotos survive. Record the original early-out as a
        # distinct replay outcome, never as permission to emit a polygon.
        labels = set(re.findall(r'^(L_[0-9A-F]+):', source, re.M))
        if set(re.findall(r'goto (L_[0-9A-F]+);', source)) - labels:
            raise ValueError('scene clip replay escaped original body')
        return ('[[maybe_unused]] static bool ' + name +
                '(Cpu &c, ps2::at1_widescreen::SceneClipStage &stage) noexcept {\n' + source + '}\n')

    lo, hi = 0x157a30, 0x157aa8
    loop = (body(emit, lo, hi).replace('goto L_00157CF8;', 'return stage.mark_culled();')
            .replace('goto L_00157AA8;', 'return true;'))
    clip_body = body(clip, 0x15884c, 0x158b58)
    # One gate before each physical append path, including the second store
    # in the inside+intersection case. Index 10 would hit the next array.
    for at in (0x1589f8, 0x158a6c, 0x158ad4):
        anchor = label(at)
        if clip_body.count(anchor) != 1:
            raise ValueError('scene clip append site drift')
        clip_body = clip_body.replace(anchor, anchor +
            '    if (c.r[22].w[0] >= ps2::at1_widescreen::SceneClipStage::capacity) return false;\n', 1)
    helpers = ('// Bounded scene replay, derived from the original 157A30/15884C/341CD8.\n'
               + replay(body(dot, 0x341cd8, 0x341d00), 'at1_scene_dot')
               + replay(clip_body, 'at1_scene_clip_plane', 'at1_scene_dot', 3)
               + replay(loop + '    return true;\n', 'at1_scene_clip_loop', 'at1_scene_clip_plane', 1))
    # Keep the loop's normal direct-entry/resume and the entire original
    # fallback byte-for-byte. Only the accepted branch goes to projection.
    anchor = label(lo)
    hook = ('    if (depth <= kMaxDepth - 2u && ' + SESSION +
            '.try_scene_side_clip(c, at1_scene_clip_loop)) {\n' + SCENE_CLIP_BUDGET_YIELD +
            '        goto L_00157AA8;\n    }\n')
    at = 'void unit_0015(Cpu &c, std::uint32_t entry, std::uint32_t depth) {\n'
    if emit.count(at) != 1 or emit.count(anchor) != 1:
        raise ValueError('scene clip producer seam drift')
    emit, projection_entry = scene_clip_projection_entry(emit, register=True)
    result = INCLUDE + emit.replace(anchor, anchor + hook, 1).replace(at, helpers + '\n' + at, 1)
    finish = label(hi)
    if result.count(finish) != 1:
        raise ValueError('scene clip projection seam drift')
    # A successful bounded clip owns the final operands before preempt.
    # The original projection label is a continuation, not a second owner.
    decor_emitted, decor_hooks = decor_quad_transform(files, result.encode())
    return decor_emitted, {'00157A30': {'unit': SCENE_CLIP_OWNER, 'kind': 'single bounded native-aperture clip',
                                        'units': SCENE_CLIP_UNITS, 'resume_on_accept': '00157AA8',
                                        'budget_resume_entry': projection_entry},
                           **decor_hooks}


def visibility_transform(source, owner, inverse=False):
    """Visibility predicates plus the two invocation boundaries in shared 0009."""
    if owner not in VISIBILITY_UNITS:
        raise ValueError('unknown visibility owner')
    original = source
    if inverse:
        if not source.startswith(INCLUDE):
            raise ValueError('native visibility include drift')
        source = source[len(INCLUDE):]
    elif sha(source.encode()) != VISIBILITY_UNITS[owner] or 'native_sprite_visible' in source:
        raise ValueError('native visibility complete AOT drift')
    for pc, unit in VISIBILITY_SITES:
        if unit != owner:
            continue
        label = f'L_{pc:08X}:\n'
        if source.count(label) != 1:
            raise ValueError('native visibility continuation drift')
        start = source.index(label)
        end = source.find('\nL_', start + len(label))
        if end < 0:
            raise ValueError('native visibility continuation boundary drift')
        block = source[start:end]
        before = 'const bool t = c.r[2].d[0] != 0ull;'
        after = f'const bool t = !{SESSION}.native_sprite_visible(c, 0x{pc:08X}u);'
        if inverse:
            before, after = after, before
        if block.count(before) != 1:
            raise ValueError('native visibility rejection branch drift')
        source = source[:start] + block.replace(before, after, 1) + source[end:]
    if owner == PORTRAIT_INVOKE_UNIT:
        for pc, method in PORTRAIT_INVOKE_SITES:
            label = f'L_{pc:08X}:\n'
            hook = f'    {SESSION}.{method}(c);\n'
            before, after = (label + hook, label) if inverse else (label, label + hook)
            if source.count(before) != 1:
                raise ValueError('portrait invocation boundary drift: ' + method)
            source = source.replace(before, after, 1)
    if inverse:
        if sha(source.encode()) != VISIBILITY_UNITS[owner] or visibility_transform(source, owner) != original:
            raise ValueError('native visibility inverse complete AOT drift')
        return source
    return INCLUDE + source


def visibility_original(source, owner):
    if owner not in VISIBILITY_UNITS:
        raise ValueError('unknown visibility owner')
    if sha(source.encode()) == VISIBILITY_UNITS[owner]:
        return source
    return visibility_transform(source, owner, inverse=True)


ARROW_QUAD_ANCHOR = 'L_00114490:\n'
ARROW_QUAD_CALL = f'    {SESSION}.category_arrow_quad(c);\n'

def observed_store(store, expression):
    """Keep the source packet byte-for-byte; publish layout evidence beside it.

    The native renderer owns the projection. Helpers still calculate the
    presentation endpoints used by pointer receipts and owned HUD capture,
    but their return values must never replace the game's XYZ stores.
    """
    return store + f'    (void){expression};\n'

def category_arrow_stage(source, inverse=False):
    """Observe exact final stores without changing any packet fields."""
    start,end=source.index('L_0011449C:\n'),source.index('L_00114720:\n')
    body=source[start:end]
    for offset in (48,64):
        old=f'    st64((c.r[13].w[0] + {offset}u), c.r[15].d[0]);\n'
        new=observed_store(old, SESSION+'.category_arrow_xyz(c, c.r[15].d[0])')
        before,after=(new,old) if inverse else (old,new)
        if body.count(before)!=1: raise ValueError('category arrow packet seam drift')
        body=body.replace(before,after,1)
    source=source[:start]+body+source[end:]
    before,after=ARROW_QUAD_ANCHOR,ARROW_QUAD_ANCHOR+ARROW_QUAD_CALL
    if inverse: before,after=after,before
    if source.count(before)!=1: raise ValueError('category arrow quad seam drift')
    return source.replace(before,after,1)


def portrait_stage(source, inverse=False):
    # Add only a read-only observer after each writer's second original XYZ.
    # Apply last, reverse first; the exact pre-existing arrows and HUD
    # observers keep their own source-preserving contracts.
    for kind, lo, hi, after in (
        (0, '001147E8', '00114A28', f'    {SESSION}.hud_panel_store(c, c.r[17].w[0], (c.r[13].w[0] + 64u), c.r[14].d[0]);\n'),
        (3, '0011449C', '00114720', observed_store('    st64((c.r[13].w[0] + 64u), c.r[15].d[0]);\n',
                                                 f'{SESSION}.category_arrow_xyz(c, c.r[15].d[0])')),
    ):
        a, b = source.index(f'L_{lo}:\n'), source.index(f'L_{hi}:\n')
        new = after + f'    {SESSION}.portrait_packet_store(c, {kind}u);\n'
        needle, replacement = (new, after) if inverse else (after, new)
        body = source[a:b]
        if body.count(needle) != 1:
            raise ValueError(f'portrait writer seam drift: kind {kind}')
        source = source[:a] + body.replace(needle, replacement, 1) + source[b:]
    return source


def portrait_validation_source(source):
    """Validation-only projection for consumers with pre-portrait body pins."""
    return portrait_stage(source, inverse=True) if '.portrait_packet_store(' in source else source


def hud_value_store(old, expression, base, offset, value='c.r[14].d[0]'):
    """Preserve source bytes, then observe layout and stamp the stored endpoint."""
    new = observed_store(old, SESSION+'.'+expression)
    if expression.startswith('party_panel_xyz(c, '):
        sprite = expression[len('party_panel_xyz(c, '):expression.rfind(', ')]
        new += f'    {SESSION}.hud_panel_store(c, {sprite}, (c.r[{base}].w[0] + {offset}u), {value});\n'
    elif expression.startswith('party_number_xyz(c, '):
        new += f'    {SESSION}.hud_number_store(c, (c.r[{base}].w[0] + {offset}u), {value});\n'
    return new


def party_bar_stage(source, inverse=False):
    a,b=source.index('L_0010F6A4:\n'),source.index('L_0010F7E0:\n')
    body=source[a:b]
    old='    st64((c.r[13].w[0] + 8u), c.r[14].d[0]);\n'
    new=observed_store(old, SESSION+'.party_bar_xyz(c, c.r[14].d[0])')
    new+=f'    {SESSION}.hud_bar_store(c, (c.r[13].w[0] + 8u), c.r[14].d[0]);\n'
    tail = ('    st32((c.r[16].w[0]), c.r[15].w[0]);\n'
            '    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));\n')
    observed = tail.replace('\n', '\n    ps2::at1_battle_hud::record_party_bar(c);\n', 1)
    if inverse:
        if body.count(observed)!=1: raise ValueError('party bar tail inverse drift')
        body=body.replace(observed,tail,1)
        if body.count(new)!=2 or body.count(old)!=3: raise ValueError('party bar inverse drift')
        body=body.replace(new,old)
    else:
        if body.count(old)!=3 or body.count(tail)!=1: raise ValueError('party bar packet drift')
        first,rest=body.split(old,1)
        body=first+old+rest.replace(old,new).replace(tail,observed,1)
    return source[:a]+body+source[b:]


def composition_original(name, source):
    """Inverse exact supported producers; authenticate each complete original."""
    if name == SORTED_MODEL_UNIT:
        if sha(source.encode()) == COMPOSITION_UNITS[name]:
            return source
        if not source.startswith(INCLUDE):
            raise ValueError('missing sorted model include')
        raw = sorted_model_stage(source[len(INCLUDE):], inverse=True)
        if sha(raw.encode()) != COMPOSITION_UNITS[name]:
            raise ValueError('sorted model inverse complete source drift')
        return raw
    if name not in ('unit_0003.cpp','unit_0005.cpp','unit_0006.cpp','unit_0013.cpp'):
        raise ValueError('unsupported wide inverse unit')
    if name == 'unit_0013.cpp':
        accepted = (COMPOSITION_UNITS[name], FASTBOOT_0013_SHA256)
        if sha(source.encode()) in accepted: return source
        if not source.startswith(INCLUDE): raise ValueError('missing canonical model wide prefix')
        raw = model_visibility_stage(source[len(INCLUDE):], inverse=True)
        movie = MOVIE_ANCHOR.replace('\n', '\n' + MOVIE_CALL, 1)
        if raw.count(movie) != 1: raise ValueError('model inverse movie seam drift')
        raw = raw.replace(movie, MOVIE_ANCHOR, 1)
        if sha(raw.encode()) not in accepted: raise ValueError('model inverse complete source drift')
        return raw
    if sha(source.encode()) == COMPOSITION_UNITS[name]:
        return source
    if not source.startswith(INCLUDE):
        raise ValueError('missing canonical wide prefix')
    raw=source[len(INCLUDE):]
    burst = name in ('unit_0003.cpp','unit_0005.cpp') and raw.startswith(BATTLE_HUD_INCLUDE)
    if burst:
        raw=raw[len(BATTLE_HUD_INCLUDE):]
    raw=raw.replace(".category_panel_xyz(", ".party_panel_xyz(").replace(".list_number_xyz(", ".party_number_xyz(")
    if name=='unit_0003.cpp': raw=party_bar_stage(raw,inverse=True)
    if name=='unit_0005.cpp':
        raw=portrait_stage(raw,inverse=True)
        raw=encounter_tint_stage(raw,inverse=True)
        raw=encounter_packet_stage(raw,inverse=True)
        raw=category_arrow_stage(raw,inverse=True)
    for pc, unit, lo, hi, base, offset, expression in VALUE_SITES:
        if name != f'unit_{unit}.cpp': continue
        old=f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
        wrapped=hud_value_store(old,expression,base,offset)
        if burst:
            wrapped+=BATTLE_SPRITE_STORES.get(pc,'')
        if raw.count(wrapped)!=1: raise ValueError('wide inverse seam drift')
        raw=raw.replace(wrapped,old,1)
    if name=='unit_0006.cpp':
        raw=encounter_type0_stage(raw,inverse=True)
        old='    st64((c.r[19].w[0] + 88u), c.r[17].d[0]);\n'
        wrapped=hud_value_store(old,'party_number_xyz(c, c.r[17].d[0])',19,88,'c.r[17].d[0]')
        if raw.count(wrapped)!=1: raise ValueError('wide numeric inverse seam drift')
        raw=raw.replace(wrapped,old,1)
    if sha(raw.encode()) != COMPOSITION_UNITS[name]:
        raise ValueError('wide inverse complete source drift')
    return raw


def encounter_tint_stage(source, inverse=False):
    hooked = GAUGE_TINT_LABEL + GAUGE_TINT_CALL
    before, after = (hooked, GAUGE_TINT_LABEL) if inverse else (GAUGE_TINT_LABEL, hooked)
    if source.count(before) != 1 or (not inverse and GAUGE_TINT_CALL in source):
        raise ValueError('encounter tint seam drift')
    return source.replace(before, after, 1)


def encounter_packet_stage(source, inverse=False):
    hooked = GAUGE_PACKET_LABEL + GAUGE_PACKET_CALL
    before, after = (hooked, GAUGE_PACKET_LABEL) if inverse else (GAUGE_PACKET_LABEL, hooked)
    if source.count(before) != 1 or (not inverse and GAUGE_PACKET_CALL in source):
        raise ValueError('encounter packet tail seam drift')
    return source.replace(before, after, 1)


def encounter_type0_stage(source, inverse=False):
    start, end = GAUGE_TYPE0_LABEL, 'L_00118B90:\n'
    if source.count(start) != 1 or source.count(end) != 1 or source.index(start) >= source.index(end):
        raise ValueError('encounter type0 dispatch boundary drift')
    a,b=source.index(start),source.index(end)
    body=source[a:b]
    before=GAUGE_TYPE0_CALL_ANCHOR
    after=before.replace('    c.budget -= 5;\n', GAUGE_TYPE0_TARGET + '    c.budget -= 5;\n')
    seam=GAUGE_TYPE0_LABEL+GAUGE_TYPE0_CALL
    if inverse:
        if body.count(seam)!=1 or body.count(after)!=1:
            raise ValueError('encounter type0 inverse seam drift')
        body=body.replace(seam,GAUGE_TYPE0_LABEL,1).replace(after,before,1)
    else:
        if body.count(before)!=1 or GAUGE_TYPE0_CALL in body or GAUGE_TYPE0_TARGET in body:
            raise ValueError('encounter type0 call seam drift')
        body=body.replace(GAUGE_TYPE0_LABEL,seam,1).replace(before,after,1)
    return source[:a]+body+source[b:]


def model_visibility_stage(source, inverse=False):
    a, b = source.index('L_0014FCCC:\n'), source.index('L_0014FD2C:\n')
    body = source[a:b]
    old, new = (MODEL_VISIBILITY_NEW, MODEL_VISIBILITY_OLD) if inverse else (MODEL_VISIBILITY_OLD, MODEL_VISIBILITY_NEW)
    if body.count(old) != 1 or (not inverse and 'native_model_visible' in source):
        raise ValueError('model visibility branch drift')
    return source[:a] + body.replace(old, new, 1) + source[b:]


def sorted_model_stage(source, inverse=False):
    for pc, (old, new) in SORTED_MODEL_CHANGES.items():
        label = f'L_{pc}:\n'
        if source.count(label) != 1:
            raise ValueError('sorted model label drift: ' + pc)
        start = source.index(label) + len(label)
        end = source.find('\nL_', start)
        body = source[start:] if end == -1 else source[start:end + 1]
        before, after = (new, old) if inverse else (old, new)
        if body.count(before) != 1:
            raise ValueError('sorted model statement drift: ' + pc)
        offset = start + body.index(before)
        source = source[:offset] + after + source[offset + len(before):]
    return source


def composition_transform(files, apply):
    texts = {}
    for name, digest in COMPOSITION_UNITS.items():
        accepted = (digest, FASTBOOT_0013_SHA256) if name == 'unit_0013.cpp' else (digest,)
        if name not in files or sha(files[name]) not in accepted:
            raise ValueError('pinned composition unit SHA-256 drift: ' + name)
        texts[name] = files[name].decode('utf-8', errors='strict')
    hooks = {}
    bar=party_bar_stage(texts['unit_0003.cpp'])
    for pc in ('0010F784','0010F7BC'):
        hooks[pc]={'unit':'unit_0003.cpp','kind':'scoped party bar XYZ'}
    if apply: texts['unit_0003.cpp']=bar
    for pc, unit, lo, hi, base, offset, expression in VALUE_SITES:
        name = f'unit_{unit}.cpp'
        text = texts[name]
        start, end = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        if text.count(start) != 1 or text.count(end) != 1 or text.index(end) <= text.index(start):
            raise ValueError('composition function boundaries drift')
        a, b = text.index(start), text.index(end)
        body = text[a:b]
        old = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
        new = hud_value_store(old,expression,base,offset)
        new += BATTLE_SPRITE_STORES.get(pc,'')
        if body.count(old) != 1:
            raise ValueError(f'composition XYZ store drift {pc:08X}')
        hooks[f'{pc:08X}'] = {'unit': name, 'kind': 'native XYZ observation', 'statement_sha256': sha(old.encode())}
        if pc == 0x115c8c:
            hooks[f'{pc:08X}']['scene_party'] = 'observe complete retail Burst fill packet'
        if apply:
            texts[name] = text[:a] + body.replace(old, new, 1) + text[b:]
    # Alternate numeric font second endpoint uses r17, not the common r14.
    name='unit_0006.cpp'
    old='    st64((c.r[19].w[0] + 88u), c.r[17].d[0]);\n'
    if texts[name].count(old)!=1: raise ValueError('list numeric second XYZ store drift')
    hooks['0011A1B0']={'unit':name,'kind':'list numeric XYZ value','statement_sha256':sha(old.encode())}
    if apply: texts[name]=texts[name].replace(old,hud_value_store(old,'party_number_xyz(c, c.r[17].d[0])',19,88,'c.r[17].d[0]'),1)
    for pc, src, offset in TILED_SITES:
        name = 'unit_0008.cpp'
        old = f'    st64((c.r[15].w[0] + {offset}u), c.r[{src}].d[0]);\n'
        expression = f'party_panel_xyz(c, ld32(ld32((c.r[29].w[0] + 36u))), c.r[{src}].d[0])'
        new = hud_value_store(old,expression,15,offset,f'c.r[{src}].d[0]')
        text = texts[name]
        a, b = text.index('L_00120C80:\n'), text.index('L_00120CB0:\n')
        body = text[a:b]
        if body.count(old) != 1:
            raise ValueError(f'tiled panel XYZ seam drift {pc:08X}')
        hooks[f'{pc:08X}'] = {'unit': name, 'kind': 'tiled XYZ value', 'statement_sha256': sha(old.encode())}
        if apply:
            texts[name] = text[:a] + body.replace(old, new, 1) + text[b:]
    name = 'unit_0008.cpp'
    for pc, start, end, base, source, offset in BATTLE_HUD_TILES:
        text = texts[name]
        a, b = text.index('L_'+start+':\n'), text.index('L_'+end+':\n')
        body = text[a:b]
        value = f'c.r[{source}].d[0]'
        old = f'    st64((c.r[{base}].w[0] + {offset}u), {value});\n'
        # The second endpoint is the delay slot of a conditional branch.
        # Keep the condition captured before the store and observe the stored
        # value before either branch outcome, without changing the packet.
        delay_store = None
        if pc == 0x1205c0:
            delay_store = old.strip()
            old = ('    { const bool t = c.r[23].d[0] != c.r[15].d[0]; '
                   + delay_store + '  if (t) { goto L_00120724; } }\n')
        if body.count(old) != 1:
            raise ValueError(f'battle HUD XYZ seam drift {pc:08X}')
        hooks[f'{pc:08X}'] = {'unit': name, 'kind': 'scoped battle HUD XYZ',
                              'statement_sha256': sha(old.encode())}
        if apply:
            new = hud_value_store(old,f'party_panel_xyz(c, 0x49d7c8u, {value})',base,offset,value)
            if delay_store is not None:
                observed = hud_value_store(delay_store+'\n',
                    f'party_panel_xyz(c, 0x49d7c8u, {value})',base,offset,value)
                new = old.replace(delay_store, observed.rstrip('\n'), 1)
            texts[name] = text[:a] + body.replace(old, new, 1) + text[b:]
    for pc, src in FALLBACK_SITES:
        name = 'unit_000C.cpp'
        load = f'    ld128((c.r[{src}].w[0]) & ~15u, c.r[15]);\n'
        store = '    st128((c.r[14].w[0] + 16u) & ~15u, c.r[15]);\n'
        old = load + store
        new = load + observed_store(store, f'{SESSION}.observe_text_cache_miss(c)')
        if texts[name].count(old) != 1:
            raise ValueError(f'composition fallback XYZ store drift {pc:08X}')
        hooks[f'{pc:08X}'] = {'unit': name, 'kind': 'packed XYZ value', 'statement_sha256': sha(old.encode())}
        if apply:
            texts[name] = texts[name].replace(old, new, 1)
    if texts['unit_0013.cpp'].count(MOVIE_ANCHOR) != 1:
        raise ValueError('actual movie strip submission seam drift')
    hooks['0014D554'] = {'unit': 'unit_0013.cpp', 'kind': 'movie strip submission',
                         'statement_sha256': sha(MOVIE_ANCHOR.encode())}
    if apply:
        label, first = MOVIE_ANCHOR.splitlines(keepends=True)
        texts['unit_0013.cpp'] = texts['unit_0013.cpp'].replace(MOVIE_ANCHOR, label + MOVIE_CALL + first, 1)
    model = model_visibility_stage(texts['unit_0013.cpp'])
    hooks['0014FCEC'] = {'unit': 'unit_0013.cpp', 'kind': 'native static model horizontal visibility',
                          'statement_sha256': sha(MODEL_VISIBILITY_OLD.encode())}
    if apply: texts['unit_0013.cpp'] = model
    sorted_models = sorted_model_stage(texts[SORTED_MODEL_UNIT])
    for pc, (old, _) in SORTED_MODEL_CHANGES.items():
        hooks[pc] = {'unit': SORTED_MODEL_UNIT, 'kind': 'native sorted model horizontal visibility',
                     'statement_sha256': sha(old.encode())}
    if apply: texts[SORTED_MODEL_UNIT] = sorted_models
    original_arrow=texts['unit_0005.cpp']
    changed_arrow=category_arrow_stage(original_arrow)
    for pc in ('00114490','001146EC','0011471C'):
        hooks[pc]={'unit':'unit_0005.cpp','kind':'source-scoped category arrow XYZ'}
    prepared_leaf = encounter_packet_stage(changed_arrow)
    hooks['00114914']={'unit':'unit_0005.cpp','kind':'source-scoped native encounter packet tail'}
    tinted = encounter_tint_stage(prepared_leaf)
    hooks['0011660C']={'unit':'unit_0005.cpp','kind':'source-scoped native encounter alpha modulation'}
    for pc in ('00114A00', '0011471C'):
        hooks[pc]['portrait'] = 'source-bound ordered native-scene packet observation'
    if apply: texts['unit_0005.cpp']=portrait_stage(tinted)
    layout = encounter_type0_stage(texts['unit_0006.cpp'])
    hooks['00118B58']={'unit':'unit_0006.cpp','kind':'source-scoped native encounter type0 layout'}
    if apply: texts['unit_0006.cpp']=layout

    gauge = texts[GAUGE_UNIT]
    for start, resume, call_budget, method in GAUGE_SPANS:
        label = f'L_{start:08X}:\n'
        call = (f'    c.budget -= {call_budget};\n'
                f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{resume:08X}u);')
        a = gauge.index(label) + len(label)
        b = gauge.index(call)
        if a >= b or gauge.count(label) != 1 or gauge.count(call) != 1:
            raise ValueError('encounter gauge preparation seam drift')
        hooks[f'{start:08X}'] = {'unit': GAUGE_UNIT, 'kind': 'native encounter ' + method,
                                'resume_after_call': f'{resume:08X}',
                                'statement_sha256': sha(gauge[a:b].encode())}
        if apply:
            prep = f'    ps2::at1_encounter_gauge::{method}(c);\n'
            if method == 'prepare_fill':
                prep += GAUGE_PREPARED_SOURCE
            gauge = gauge[:a] + prep + gauge[b:]
    resume = 'L_001CAE58:\n'
    if gauge.count(resume) != 1:
        raise ValueError('encounter list completion seam drift')
    hooks['001CAE58']={'unit':GAUGE_UNIT,'kind':'commit complete authored HUD; retain non-raster GS writes'}
    if apply:
        gauge = gauge.replace(resume, resume + GAUGE_FINISH_SOURCE, 1)
    texts[GAUGE_UNIT] = gauge
    return {n: ((GAUGE_INCLUDE if n == GAUGE_UNIT else INCLUDE) +
                (BATTLE_HUD_INCLUDE if n in ('unit_0003.cpp','unit_0005.cpp') else '') + t).encode()
            for n, t in texts.items()}, hooks


def input_binding(files, elf):
    return {'format': 'at1-widescreen-unit-input-v1', 'elf': elf_binding(elf),
            'files': {name: sha(data) for name, data in files.items()}, 'hooks': sites(files)}


def snapshot(folder, elf):
    return input_binding(read_inputs(folder), elf)


def instrument(folder, output, elf, binding):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists():
        raise ValueError('refusing existing output; supply fresh OWNED generated destination')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('input/output overlap')
    files = read_inputs(folder)
    if binding != input_binding(files, elf):
        raise ValueError('source/generated input hash binding drift')
    transformed = dict(files)
    owner = 'unit_0090.cpp'
    text = files[owner].decode('utf-8').replace(ANCHOR_3D, ANCHOR_3D.replace(DIV_1, DIV_1 + CALL_3D), 1)
    transformed[owner] = (INCLUDE + text).encode('utf-8')
    owner = 'unit_0028.cpp'
    original = PREFIX_2D + SIX_2D + TAIL_2D
    replacement = original + CALL_2D
    text = files[owner].decode('utf-8').replace(original, replacement, 1)
    transformed[owner] = (INCLUDE + text).encode('utf-8')
    composed, _ = composition_transform(files, apply=True)
    transformed.update(composed)
    transformed[BATTLE_BURST_OWNER] = battle_burst_invocation(files[BATTLE_BURST_OWNER]).encode()
    for owner in VISIBILITY_UNITS:
        transformed[owner] = visibility_transform(files[owner].decode(), owner).encode()
    transformed[SCENE_CLIP_OWNER], _ = scene_clip_transform(files)
    q38, _ = q38_transform(files)
    transformed.update(q38)
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-widescreen-unit-output-v1', 'input': binding,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'adapter_sources': {name: sha((project / name).read_bytes()) for name in ADAPTER_SOURCES},
               'hooks': binding['hooks'], 'files': {n: sha(b) for n, b in transformed.items()}}
    # Detect source drift before publishing; write only the exclusively created tree.
    if files != read_inputs(folder):
        raise ValueError('generated input changed during bound copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for name, data in transformed.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
        with (output / RECEIPT_NAME).open('x', encoding='utf-8') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def load_binding(path):
    path = plain_path(path)
    if path.stat().st_size > 4 << 20:
        raise ValueError('binding size bound')

    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError('duplicate binding key: ' + key)
            result[key] = value
        return result

    return json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique,
                      parse_constant=lambda value: (_ for _ in ()).throw(ValueError('invalid JSON constant: ' + value)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    binding = plain_path(args.binding)
    # Snapshots must not mutate the input either (including an existing directory's ancestor).
    folder = plain_path(args.input).resolve()
    if binding.resolve().is_relative_to(folder):
        parser.error('binding must be outside input')
    if args.operation == 'snapshot':
        data = snapshot(args.input, args.elf)
        with binding.open('x', encoding='utf-8') as stream:
            json.dump(data, stream, indent=2)
            stream.write('\n')
        print('generated widescreen input snapshot created; review/bind before apply')
    else:
        if args.output is None:
            parser.error('apply requires --output')
        result = instrument(args.input, args.output, args.elf, load_binding(binding))
        print(json.dumps({'hooks': result['hooks'], 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()


