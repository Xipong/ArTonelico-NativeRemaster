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
    lookup = part(source('0083'), 0x30d2c4, 0x30d32c)
    renderer = part(stock, 0x12c2a4, 0x12c36c)
    fade = part(source('0004'), 0x1138f4, 0x113900)
    length = part(source('00B5'), 0x3d7064, 0x3d71a0)
    function = (
        'void draw_save_{name}(Cpu &c, unsigned depth) {{\n'
        'c.r[18]=c.r[5];c.r[19]=c.r[4];c.r[20]=c.r[6];c.f[20]=0x3f800000u;\n'
        '{widget}L_0012D640: return;\n'
        'L_0012DD38: throw std::runtime_error("unexpected empty widget");\n}}\n'
    )
    output.write_text(
        '#include "ps2/cpu.hpp"\n#include "ps2/fpu.hpp"\n#include "ps2/memory.hpp"\n'
        '#include "ps2/mmi.hpp"\n#include "ps2/generated.hpp"\n#include "at1_ui_text.hpp"\n'
        '#include <stdexcept>\nvoid record_save_glyph(ps2::Cpu &);\n'
        'namespace gen {\nusing namespace ps2;\n'
        'void unit_000C(Cpu &,unsigned,unsigned);\n'
        'void unit_00B5(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry!=254)throw std::runtime_error("unexpected strlen entry");\n'+length+'}\n'
        'void unit_0004(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry!=256)throw std::runtime_error("unexpected alpha entry");\n'+fade+'}\n'
        'void unit_000B(Cpu &c,unsigned entry,unsigned depth) {\n'
        'if(entry==2){::record_save_glyph(c);return;}\n'
        'if(entry!=4)throw std::runtime_error("unexpected 3D glyph-run entry");\n'+renderer+'}\n'
        'void save_location_source(Cpu &c) {\n'+lookup+
        'L_0030D32C: return;\nL_0030D268: throw std::runtime_error("unexpected actor loop");\n}\n'
        + ''.join(function.format(name=name,widget=part(unit,0x12d4d8,0x12d584)+part(unit,0x12d638,0x12d640))
                  for name,unit in [('original',stock),('localized',localized)]) +
        'void save_location_draw(Cpu &c,bool enabled) {\n'
        'if(enabled)draw_save_localized(c,0);else draw_save_original(c,0);\n}\n}\n',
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
    shared.command([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-O1', '-w',
                    '-ffunction-sections', '-fdata-sections',
                     '-I', PROJECT/'native', '-I', shared.RUNTIME,
                    PROJECT/'tests/ui/native_save_location_cpu.cpp', slices,
                    *shared.ui_text_sources(PROJECT),
                    PROJECT/'native/at1_font_raster.cpp', PROJECT/'native/at1_name_text.cpp',
                    PROJECT/'native/at1_story_controls.cpp', '-Wl,--gc-sections', '-o', exe])
    return [exe,shared.ELF,package]


def test_playtime_caption_reaches_both_original_draw_consumers(save_consumer):
    result = shared.command(save_consumer)
    assert 'SAVE_TIME both_type15_templates=PASS stock_projection=PASS numeric_rail=PASS' in result.stdout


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
    assert 'SAVE_LOCATION area=681/683 both_widgets=PASS' in result.stdout
    print(result.stdout)
