"""Native source sprite draws and original six System actions, CPU fixture."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import shlex
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_ui_text_units as ui
import instrument_screen_ui_units as screen
import instrument_texture_residency_units as residency
from test_native_system_page import consumer_unit
class OriginalSystemMouse(unittest.TestCase):
    def test_source_sprite_draws_and_original_handlers(self):
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        generated=os.environ.get('AT1_SYSTEM_MENU_GENERATED')
        if not generated or not elf.is_file():self.skipTest('exact private ELF/AOT required')
        data=elf.read_bytes()
        profile=ui.load_profile();image=profile.validate(data)
        page=ui.system_page_binding(profile,image)
        sources={f'unit_{x}.cpp':(Path(generated)/f'unit_{x}.cpp').read_text() for x in ('0001','0005','0006','0007','0008','000C','0073','00B5')}
        ui.validate_page_aot(profile,sources)
        header=('#include "ps2/generated.hpp"\n#include "at1_ui_screen.hpp"\n'
                '#include "at1_text_overlay.hpp"\n#include "at1_texture_labels.hpp"\n')+ui.system_page_prefix(page)
        header+='\nnamespace gen { using namespace ps2;\n'
        header+='constexpr at1_texture_labels::Binding at1_texture_label_binding{};\n'
        header+='void fixture_external(Cpu&,unsigned,unsigned,unsigned);\n'
        for u in ('0001','0003','0004','0005','0007','000E','0073'):
            header+=f'void unit_{u}(Cpu&,std::uint32_t,std::uint32_t);\n'
        for u in ('0001','0003','0004','0007','000E'):
            header+=f'void unit_{u}(Cpu &c,std::uint32_t e,std::uint32_t d){{fixture_external(c,0x{u}u,e,d);}}\n'
        name='unit_0005.cpp'
        sprite=screen.instrument_unit(name,sources[name],data)
        sprite=residency.instrument_unit(name,sprite,data)
        header+=consumer_unit(sprite,'0005',[(0x1147e8,0x114a90),(0x114ccc,0x114f44)],instrument_list=False)
        header+=consumer_unit(ui.instrument_page(sources['unit_0073.cpp'],profile),'0073',[(0x2cd43c,0x2cd860)])
        header+='}\n'
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory);(folder/'system_mouse_consumers.hpp').write_text(header)
            binary=folder/'original-system-mouse'
            runtime=ROOT/'upstream/runtime'
            command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
                *['-I'+str(p) for p in (folder,ROOT/'tests',ROOT/'native',runtime/'runtime/include',runtime/'engine/include',runtime/'host')],
                str(ROOT/'tests/input/native_system_original_mouse.cpp')]
            command += [str(ROOT/'native'/(n+'.cpp')) for n in ('at1_pointer','at1_pointer_runtime','at1_dialogue_pointer','at1_crafting_pointer','at1_recipe_pointer', 'at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_widescreen','at1_text_overlay','at1_texture_labels')]
            if os.environ.get('AT1_SYSTEM_KEYBOARD_SDL')=='1':command += ['-DAT1_SYSTEM_KEYBOARD_SDL', '-I'+os.environ['SDL2_INCLUDE_DIR'], str(ROOT/'upstream/runtime/host/keymap.cpp'), os.environ.get('SDL2_LIBRARY','-lSDL2')]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
            subprocess.run([*command,'-o',str(binary)],check=True,timeout=180)
            subprocess.run([str(binary),str(elf)],check=True,timeout=30)
if __name__=='__main__':unittest.main()






