"""Retail caption source oracle, plus optional installed menu/System ink gates.

AT1_CAPTION_CATALOG must name the real installed catalog for the optional gates.
The controlled minimal catalog never substitutes for System caption acceptance.
"""
from pathlib import Path
import os
from aot_slices import block
from native_fixture_build import NativeProgram, SANITIZERS, SECTIONS, WARNINGS, run_native
import sys
import pytest
from caption_catalog import minimal_catalog
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_screen_ui_units as native
import build_native_labels as labels
import native_ui_plan as ui


@pytest.fixture(scope='module')
def caption_fixture(tmp_path_factory):
    raw=os.environ.get('AT1_GENERATED');elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not raw or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    tmp=tmp_path_factory.mktemp('caption-source');raw=Path(raw);image=elf.read_bytes()
    profile,digest=labels.profile();header=labels.binding_header(image,profile,digest)
    ui_profile=ui.load_profile()
    header+=ui.system_page_prefix(ui.system_page_binding(ui_profile,ui_profile.validate(image)))
    source=(raw/'unit_0005.cpp').read_text();translated=native.instrument_unit('unit_0005.cpp',source,image)
    header+='\nnamespace caption_aot {using namespace ps2;constexpr unsigned kMaxDepth=192;\n'
    header+='void unit_0003(Cpu &,unsigned,unsigned);\n'
    header+='void unit_0003(Cpu &c,unsigned entry,unsigned depth){switch(entry){case 173:goto L_0010D908;case 175:goto L_0010D954;default:throw std::runtime_error("unexpected resource reload");}\n'
    header+=block((raw/'unit_0003.cpp').read_text(),0x10d908,0x10d980)+'}\n'
    header+='void unit_0004(Cpu &,unsigned,unsigned){throw std::runtime_error("unexpected palette reload");}\n'
    header+='void unit_0001(Cpu &,unsigned,unsigned){throw std::runtime_error("native work must preserve ordered slots without a flush");}\n'
    for name,value in [('retail',source),('native',translated)]:
        header+='void '+name+'(Cpu &c){unsigned depth=0;\n'+block(value,0x1147e8,0x114a28)+'}\n'
        header+='void '+name+'_stretched(Cpu &c){unsigned depth=0;\n'+block(value,0x114ccc,0x114f44)+'}\n'
    header+='}\n';(tmp/'caption_source_aot.inc').write_text(header)
    catalog=tmp/'minimal-font.at1labels';minimal_catalog(catalog,profile,digest)
    binary = NativeProgram(
        ('tests/ui/native_caption_source_cpu.cpp', 'native/at1_texture_labels.cpp', 'native/at1_widescreen.cpp',
         'native/at1_system_menu.cpp', 'native/at1_text_overlay.cpp'),
        includes=(tmp, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/host',
                  'upstream/runtime/engine/include'),
        flags=('-O1', '-g', '-ffp-contract=off', *WARNINGS, '-Wno-misleading-indentation', '-Wno-unused-label',
               *SECTIONS, '-pthread', *SANITIZERS),
        link=('-Wl,--gc-sections',), compiler='g++', timeout=360,
    ).build(tmp / 'caption-source')
    table = tmp / 'edited-battle.at1text'
    table.write_text('AT1BATTLE1\nstat.hp\tОЗ\nstat.mp\tОМ\n', encoding='utf-8')
    env = {'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1', 'PS2_AT1_BATTLE_TEXT': str(table),
           **{'PS2_AT1_NATIVE_BATTLE_' + s: '1' for s in ('NAMES', 'COMMANDS', 'HEADINGS', 'STATS')}}

    def draw(*modes):
        path = os.environ.get('AT1_CAPTION_CATALOG') if modes else catalog
        if not path:
            pytest.skip('menu and System comparison requires the real AT1_CAPTION_CATALOG')
        run_native(binary, elf, path, *modes, environment=env, timeout=60)

    return draw


def test_native_caption_source_minimal_catalog(caption_fixture):
    caption_fixture()


def test_native_caption_source_retail_catalog(caption_fixture):
    caption_fixture('menu-panels')


def test_native_system_caption_source_retail_catalog(caption_fixture):
    caption_fixture('system-root')
