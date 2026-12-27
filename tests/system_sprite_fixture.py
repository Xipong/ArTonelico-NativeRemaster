"""Compile the native screen writers and System handlers for pointer interaction tests."""
import sys
from pathlib import Path
import os
import shlex
import subprocess
import pytest
from native_compilation_fixture import compilation, planned_sources
from native_fixture_build import core_includes
from ui_source_oracle import ui_features
ROOT=Path(__file__).resolve().parents[1]
@pytest.fixture(scope="session")
def system_sprite_player(tmp_path_factory):
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    generated=os.environ.get('AT1_SYSTEM_MENU_GENERATED')
    if not generated or not elf.is_file():pytest.skip('exact private ELF/AOT required')
    sys.path.insert(0,str(ROOT/'tools'))
    import native_ui_plan as ui
    import instrument_screen_ui_units as screen
    from test_native_system_page import consumer_unit
    from native_input_link_profiles import PC_MOUSE_LINK_MODULES

    data=elf.read_bytes()
    original=compilation('text',raw=generated,elf=elf).original
    emitted,metadata=ui_features(raw=generated,elf=elf)
    ready=planned_sources(generated,elf,('texture_readiness',))
    sources={f'unit_{x}.cpp':original[f'unit_{x}.cpp'].decode() for x in ('0001','0004','0005','0006','0007','0008','000C','0073','00B5')}
    header=('#include "ps2/generated.hpp"\n#include "at1_ui_screen.hpp"\n'
            '#include "at1_text_overlay.hpp"\n#include "at1_texture_labels.hpp"\n'
            '#include "at1_ui_bindings.hpp"\nusing ps2::ui_binding::at1_system_page_binding;\n')
    widget=metadata['system_widgets']['binding']
    # Historical source oracle only: production owns no guest widget table.
    for name,values in (('root_labels',(0,7,14,21,30,39)),
                        ('root_arrows',tuple(i+d for i in widget['layout']['arrows'] for d in (0,1))),
                        ('root_meters',(22,31))):
        header+='constexpr std::array<unsigned,'+str(len(values))+'> '+name+'{'+','.join(map(str,values))+'};\n'
    header+='\nnamespace gen { using namespace ps2;\n'
    header+='constexpr at1_texture_labels::Binding at1_texture_label_binding{};\n'
    header+='void fixture_external(Cpu&,unsigned,unsigned,unsigned);\n'
    for u in ('0001','0003','0004','0005','0006','0007','0008','000E','0073'):
        header+=f'void unit_{u}(Cpu&,std::uint32_t,std::uint32_t);\n'
    for u in ('0001','0003','000E'):
        header+=f'void unit_{u}(Cpu &c,std::uint32_t e,std::uint32_t d){{fixture_external(c,0x{u}u,e,d);}}\n'
    units = {
        '0004': [(0x113df8,0x113f54)],
        '0005': [(0x11449c,0x114a90),(0x114ccc,0x114f44),(0x1158f0,0x115948),
                 (0x116d20,0x116dec),(0x117154,0x117164)],
        '0006': [(0x118fe4,0x119060)],
        '0007': [(0x11fbf0,0x11fc64),(0x11fdd0,0x11ff10)],
        '0008': [(0x120cec,0x120f24)],
    }
    for unit, ranges in units.items():
        name=f'unit_{unit}.cpp'
        source=sources[name]
        if unit in ('0004','0005'):
            source=screen.instrument_unit(name,ready[name],data)
        header+=consumer_unit(source,unit,ranges)
    header+=consumer_unit(emitted['unit_0073.cpp'].decode(),'0073',[(0x2cd43c,0x2cd860)])
    header+='}\n'
    folder=tmp_path_factory.mktemp('system-controls')
    (folder/ui.BINDINGS_HEADER).write_bytes(emitted[ui.BINDINGS_HEADER])
    (folder/'system_mouse_consumers.hpp').write_text(header)
    binary=folder/'original-system-mouse'
    runtime=ROOT/'upstream/runtime'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
        *('-I'+str(p) for p in (folder,ROOT/'tests',ROOT/'native',runtime/'runtime/include',
                                runtime/'engine/include',runtime/'host',*core_includes())),
        str(ROOT/'tests/input/native_system_original_mouse.cpp')]
    command += [str(ROOT/'native'/(n+'.cpp')) for n in (*PC_MOUSE_LINK_MODULES,'at1_text_overlay','at1_texture_labels')]
    if os.environ.get('AT1_SYSTEM_KEYBOARD_SDL')=='1':command += ['-DAT1_SYSTEM_KEYBOARD_SDL', '-I'+os.environ['SDL2_INCLUDE_DIR'], str(ROOT/'upstream/runtime/host/keymap.cpp'), os.environ.get('SDL2_LIBRARY','-lSDL2')]
    if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    subprocess.run([*command,'-o',str(binary)],check=True,timeout=180)

    def run(scenario):
        subprocess.run([binary, elf, scenario], check=True, timeout=30)

    return run
