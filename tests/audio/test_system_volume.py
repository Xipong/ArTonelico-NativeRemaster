"""Original sprite packets and original six System actions, CPU/source fixture."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import re
import shlex
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_ui_text_units as ui
import instrument_widescreen_units as wide
from test_native_system_page import consumer_unit
class OriginalSystemVolume(unittest.TestCase):
    def test_volume_packets_drag_and_handlers(self):
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        generated=os.environ.get('AT1_SYSTEM_MENU_GENERATED')
        if not generated or not elf.is_file():self.skipTest('exact private ELF/AOT required')
        profile=ui.load_profile();image=profile.validate(elf.read_bytes())
        page=ui.system_page_binding(profile,image)
        sources={f'unit_{x}.cpp':(Path(generated)/f'unit_{x}.cpp').read_text() for x in ('0001','0004','0005','0006','0007','0008','000C','0073','00B5')}
        ui.validate_page_aot(profile,sources)
        header=ui.system_page_prefix(page)
        helper=(ROOT/'upstream/runtime/runtime/include/ps2/generated.hpp').read_text()
        header+='\nnamespace ps2 {\n'+re.search(r'^inline void set32\([^\n]+\n',helper,re.M).group()+'}\n'
        header+='namespace ps2 {\n'+re.search(r'inline void fpu_compare\(.*?\n}',helper,re.S).group()+'\n}\n'
        header+='namespace gen { using namespace ps2; constexpr unsigned kMaxDepth=192;\n'
        header+='void breakpoint(Cpu &,unsigned){throw std::runtime_error("unexpected division trap");}\n'
        header+='void fixture_external(Cpu&,unsigned,unsigned,unsigned); void dispatch(Cpu&,unsigned,unsigned);\n'
        for u in ('0001','0003','0004','0005','0006','0007','0008','000E','0073'):
            header+=f'void unit_{u}(Cpu&,std::uint32_t,std::uint32_t);\n'
        for u in ('0001','0003','000E'):
            header+=f'void unit_{u}(Cpu &c,std::uint32_t e,std::uint32_t d){{fixture_external(c,0x{u}u,e,d);}}\n'
        sprite=sources['unit_0005.cpp']
        # Compose the exact source stores and adjacent native layout observers.
        begin,end=sprite.index('L_001147E8:\n'),sprite.index('L_00114A28:\n')
        body=sprite[begin:end]
        for offset in (48,64):
            old=f'    st64((c.r[13].w[0] + {offset}u), c.r[14].d[0]);\n'
            self.assertEqual(body.count(old),1)
            body=body.replace(old,wide.observed_store(old,'ps2::at1_widescreen::session().panel_xyz(c.r[17].w[0], c.r[14].d[0])'),1)
        sprite=sprite[:begin]+body+sprite[end:]
        header+=consumer_unit(sources['unit_0004.cpp'],'0004',[(0x113e98,0x113f54)])
        header+=consumer_unit(sprite,'0005',[(0x11449c,0x114a90),(0x114ccc,0x114f44),(0x1158f0,0x115948),(0x116d20,0x116dec),(0x117154,0x117164)])
        header+=consumer_unit(sources['unit_0006.cpp'],'0006',[(0x118fe4,0x119060)])
        header+=consumer_unit(sources['unit_0007.cpp'],'0007',[(0x11fbf0,0x11fc64),(0x11fdd0,0x11ff10)])
        header+=consumer_unit(sources['unit_0008.cpp'],'0008',[(0x120cec,0x120f24)])
        header+=consumer_unit(ui.instrument_page(sources['unit_0073.cpp'],profile),'0073',[(0x2cd43c,0x2cd860)])
        header+='}\n'
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory);(folder/'system_mouse_consumers.hpp').write_text(header)
            binary=folder/'original-system-mouse'
            command=[*shlex.split(os.environ.get('CXX','clang++')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
                '-I'+str(folder),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(ROOT/'tests/audio/native_system_volume.cpp')]
            command += [str(ROOT/'native'/(n+'.cpp')) for n in ('at1_pointer','at1_pointer_runtime','at1_dialogue_pointer','at1_crafting_pointer','at1_recipe_pointer', 'at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_widescreen')]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
            subprocess.run([*command,'-o',str(binary)],check=True,timeout=180)
            subprocess.run([str(binary),str(elf)],check=True,timeout=30)
if __name__=='__main__':unittest.main()





