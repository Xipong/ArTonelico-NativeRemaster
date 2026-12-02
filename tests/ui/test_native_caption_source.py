"""Retail author -> native caption values using a minimal outline catalog."""
from pathlib import Path
import os
import shlex
import struct
import subprocess
import sys
import zlib
import pytest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_screen_ui_units as native
import instrument_texture_label_units as labels


def minimal_catalog(path, profile, digest):
    from build_native_labels import FONT_FILE, HEADER, MAGIC
    font = FONT_FILE.read_bytes()
    out = bytearray(HEADER.pack(MAGIC, bytes.fromhex(profile['elf_sha256']), bytes.fromhex(digest),
                                4, len(font)) + font)
    row=profile['labels'][0];width,height=row['size']
    text='Тест'.encode()
    out+=struct.pack('<III6iI',1,0,int(row['sprite'],16),16,16,0,0,width,height,len(text))+text
    title='Система'.encode()
    out+=struct.pack('<III6iI',1,1,0x411ce0,24,24,0,0,154,32,len(title))+title
    empty_slot='НЕТ ДАННЫХ'.encode()
    out+=struct.pack('<III6iI',1,0,0x4157d0,12,12,1,0,163,16,len(empty_slot))+empty_slot
    material_tab='Сырьё'.encode()
    out+=struct.pack('<III6iI',1,0,0x412db4,13,13,1,0,38,21,len(material_tab))+material_tab
    out+=struct.pack('<I',zlib.crc32(out))
    path.write_bytes(out)


@pytest.fixture(scope='module')
def caption_fixture(tmp_path_factory):
    raw=os.environ.get('AT1_GENERATED');elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not raw or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    tmp=tmp_path_factory.mktemp('caption-source');raw=Path(raw);image=elf.read_bytes()
    profile,digest=labels.profile();header=labels.prefix(image,profile,digest)
    source=(raw/'unit_0005.cpp').read_text();translated=native.instrument_unit('unit_0005.cpp',source,image)
    def block(s,a,b):return s[s.index(f'L_{a:08X}:\n'):s.index(f'L_{b:08X}:\n')]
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
    binary=tmp/'caption-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-ffp-contract=off',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        *['-I'+str(p) for p in (tmp,ROOT/'native',ROOT/'upstream/runtime/runtime/include',
                               ROOT/'upstream/runtime/host',ROOT/'upstream/runtime/engine/include')],
        str(ROOT/'tests/ui/native_caption_source_cpu.cpp'),str(ROOT/'native/at1_texture_labels.cpp'),
        str(ROOT/'native/at1_widescreen.cpp'),str(ROOT/'native/at1_system_menu.cpp'),str(ROOT/'native/at1_text_overlay.cpp'),
        '-o',str(binary)]
    subprocess.run(command,check=True,timeout=120)
    table=tmp/'edited-battle.at1text';table.write_text('AT1BATTLE1\nstat.hp\tОЗ\nstat.mp\tОМ\n')
    env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1','PS2_AT1_BATTLE_TEXT':str(table),
        **{'PS2_AT1_NATIVE_BATTLE_'+s:'1' for s in ('NAMES','COMMANDS','HEADINGS','STATS')}}
    return binary,elf,catalog,env


def test_native_caption_source_minimal_catalog(caption_fixture):
    binary,elf,catalog,env=caption_fixture
    subprocess.run([str(binary),str(elf),str(catalog)],env=env,check=True,timeout=60)


def test_native_caption_source_retail_catalog(caption_fixture):
    catalog=os.environ.get('AT1_CAPTION_CATALOG')
    if not catalog:pytest.skip('production font/caption acceptance additionally requires AT1_CAPTION_CATALOG')
    binary,elf,_,env=caption_fixture
    subprocess.run([str(binary),str(elf),catalog,'menu-panels'],env=env,check=True,timeout=60)
