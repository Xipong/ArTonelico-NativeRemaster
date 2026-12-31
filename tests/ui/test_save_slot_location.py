"""Pinned QA card, original Save/Load region lookup and 3D text consumer."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import sys

import pytest

PROJECT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(PROJECT/'tests'), str(PROJECT/'tools')]
import compile_campaign_targets as campaign
from probe_portable import read_qa_card
from stage_nemo_qa_checkpoint import CARD_SHA256
import test_native_ui_text as shared
from native_fixture_build import runtime_core


def part(unit, start, end):
    lo, hi = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
    assert unit.count(lo) == unit.count(hi) == 1
    return unit[unit.index(lo):unit.index(hi)]


def save_slices(elf, output):
    from native_plan import NativePlan
    plan = NativePlan()
    shared.ins.ui(plan, elf, stages=())
    # Use the actual source-bound plan as admission for the raw instruction
    # slice. The single pre-instruction callback remains the production owner.
    event, = (e for e in plan.events if e[:2] == ('before', '0012D638'))
    assert event[2:] == ('0C04B0A9', 'at1_ui_text.hpp',
                         'ps2::at1_ui_text::observe', 'continue', 'cpu', 'pc')
    source = lambda unit: (shared.GENERATED/f'unit_{unit}.cpp').read_text()
    stock = source('000B')
    label = 'L_0012D638:\n'
    assert stock.count(label) == 1
    localized = stock.replace(label, label + '    ps2::at1_ui_text::observe(c, 0x0012D638u);\n', 1)
    lookup = part(source('0083'), 0x30d2c4, 0x30d47c)
    glyph_event, = (e for e in plan.events if e[:2] == ('before', '0012C320'))
    assert glyph_event[2:] == ('0C04B025', 'at1_ui_text.hpp',
                              'ps2::at1_ui_text::observe', 'continue', 'cpu', 'pc')
    renderer = part(stock, 0x12c2a4, 0x12c36c)
    assert renderer.count('    c.budget -= 10;') == 1
    renderer = renderer.replace('    c.budget -= 10;', '    if (save_localized) ps2::at1_ui_text::observe(c, 0x0012C320u);\n    c.budget -= 10;', 1)
    glyph_quad = part(stock, 0x12c094, 0x12c2a4)
    # Dispatch through the actual descriptor type and the bound retail
    # jump table. Type 20 subtracts the full measured width in the delay slot at 12d708.
    timer = part(stock, 0x12d67c, 0x12d70c) + part(stock, 0x12d7a4, 0x12d7dc)
    digit_measure = part(source('0006'), 0x11955c, 0x1195f4)
    digit_index = part(source('000C'), 0x130618, 0x130650)
    fade = part(source('0004'), 0x1138f4, 0x113900)
    length = part(source('00B5'), 0x3d7064, 0x3d71a0)
    function = (
        'void draw_save_{name}(Cpu &c, unsigned depth) {{\n'
        'c.r[18]=c.r[5];c.r[19]=c.r[4];c.r[20]=c.r[6];c.f[20]=ld32(c.r[6].w[0]);\n'
        '{widget}L_0012D640: return;\n'
        'L_0012DD38: throw std::runtime_error("unexpected empty widget");\n}}\n'
    )
    output.write_text(
        '#include "ps2/cpu.hpp"\n#include "ps2/fpu.hpp"\n#include "ps2/memory.hpp"\n'
        '#include "ps2/mmi.hpp"\n#include "ps2/generated.hpp"\n#include "at1_ui_text.hpp"\n'
        '#include <stdexcept>\nvoid record_save_glyph(ps2::Cpu &);\nvoid record_save_number(ps2::Cpu &);\nvoid format_save_number(ps2::Cpu &);\n'
        'namespace ps2 { void dispatch(Cpu &,unsigned,unsigned) { throw std::runtime_error("unexpected save dispatch"); } }\n'
        'namespace gen {\nusing namespace ps2;\nbool save_localized;\n'
        'void unit_000C(Cpu &,unsigned,unsigned);\n'
        'void unit_00B5(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry==225){::format_save_number(c);return;}\n'
        'if(entry!=254)throw std::runtime_error("unexpected strlen entry");\n'+length+'}\n'
        'void unit_0006(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry!=106)throw std::runtime_error("unexpected number measurement entry");\n'+digit_measure+'}\n'
        'void save_digit_index(Cpu &c) {\n'+digit_index+'}\n'
        'void save_glyph_quad(Cpu &c,unsigned depth) {\n'+glyph_quad+'}\n'
        'void unit_0004(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry!=256)throw std::runtime_error("unexpected alpha entry");\n'+fade+'}\n'
        'void unit_000B(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry==2){::record_save_glyph(c);return;}\n'
        'if(entry==9){::record_save_number(c);return;}\n'
        'if(entry==999)goto L_0012C300;\n'
        'if(entry!=4)throw std::runtime_error("unexpected 3D glyph-run entry");\n'+renderer+'}\n'
        'void save_location_source(Cpu &c) {\n'+lookup+
        'L_0030D47C: return;\nL_0030D268: throw std::runtime_error("unexpected actor loop");\n}\n'
        + ''.join(function.format(name=name,widget=part(unit,0x12d4d8,0x12d584)+part(unit,0x12d638,0x12d640))
                  for name,unit in [('original',stock),('localized',localized)]) +
        'void save_location_draw(Cpu &c,bool enabled) {\n'
        'save_localized=enabled; if(enabled)draw_save_localized(c,0);else draw_save_original(c,0);\n}\n'
        'void resume_save_glyphs(Cpu &c) {unit_000B(c,999,0); }\n'
        + 'void save_number_draw(Cpu &c,unsigned depth) {\n'
        'c.r[18]=c.r[5];c.r[19]=c.r[4];c.r[20]=c.r[6];c.f[20]=ld32(c.r[6].w[0]);\n'
        'if(ld32(0x9857f8+4*ld16(c.r[5].w[0]+12))!=0x12d67c)'
        'throw std::runtime_error("unexpected save number dispatch");\n'
        +timer+'L_0012D7DC: return;\n}\n}\n',
        encoding='utf-8',
    )


@pytest.fixture(scope='module')
def save_consumer(tmp_path_factory):
    if not shared.ELF or not shared.ELF.is_file() or not shared.GENERATED or not shared.GENERATED.is_dir():
        pytest.skip('requires the pinned Japanese retail ELF and text-stage AOT')
    tmp_path = tmp_path_factory.mktemp('save-consumer')
    elf = shared.ELF.read_bytes()
    package = os.environ.get('AT1_TEST_SAVE_UI')
    if not package:
        authored = json.loads((PROJECT/'localization/ru-campaign/ui.targets.json').read_bytes())
        package = tmp_path/'ui.at1ui'
        package.write_bytes(shared.comp.compile_package(elf,campaign.ui_catalog(elf,authored))[0])
    slices = tmp_path/'save-location-slices.cpp'
    save_slices(elf,slices)
    exe = tmp_path/'save-location-cpu'
    # COFF resolves the shared UI fixture's input hooks and the Win32 font
    # imports before dropping unused sections, even for this headless slice.
    win = (PROJECT/'native/at1_input_prompts.cpp', '-lgdi32') if os.name == 'nt' else ()
    shared.command([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-O1', '-w',
                    '-ffunction-sections', '-fdata-sections',
                     '-I', PROJECT/'native', '-I', shared.RUNTIME, '-I', runtime_core()/'runtime/include',
                    PROJECT/'tests/ui/native_save_location_cpu.cpp', slices,
                    *shared.ui_text_sources(PROJECT),
                    PROJECT/'native/at1_font_raster.cpp', PROJECT/'native/at1_name_text.cpp',
                    PROJECT/'native/at1_story_controls.cpp', *win, '-Wl,--gc-sections', '-o', exe])
    return [exe,shared.ELF,package]


def test_all_save_locations_and_numeric_rail(save_consumer):
    result = shared.command(save_consumer)
    assert 'SAVE_LOCATION all_770=PASS both_widgets=PASS' in result.stdout
    assert 'SAVE_TIME actual_right_aligned_digits=PASS' in result.stdout
    print(result.stdout)


def test_qa_save_location_reaches_original_draw_consumer(tmp_path, save_consumer):
    archive = os.environ.get('AT1_QA_CARD_ARCHIVE')
    if not archive:
        pytest.skip('requires the pinned Viola QA card')
    card = read_qa_card(Path(archive))
    assert hashlib.sha256(card).hexdigest() == CARD_SHA256
    # In this pinned card, 0x15ea0 is the first data cluster of GAMEFILE.
    # The retail loader at 0x13bd40/0x13bde8 copies 48 bytes at file +9.
    header = card[0x15ea0 + 9:0x15ea0 + 9 + 48]
    assert header[0] and header[8] == 10 and struct.unpack_from('<H', header, 16)[0] == 681
    assert struct.unpack_from('<I', header, 20)[0] == 804
    header_file = tmp_path/'slot-header'
    header_file.write_bytes(header)
    result = shared.command([*save_consumer,header_file])
    assert 'SAVE_LOCATION all_770=PASS both_widgets=PASS' in result.stdout
    print(result.stdout)
