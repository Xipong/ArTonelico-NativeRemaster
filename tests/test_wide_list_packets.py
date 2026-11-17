"""Execute pinned type25/cap/fill AOT packet producers, no GPU or game build."""
from pathlib import Path
import os,sys,hashlib,tempfile,subprocess,shlex
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_widescreen_units as wide

def main():
    generated=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);elf=Path(os.environ['AT1_ELF'])
    files={n:(generated/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    out,_=wide.composition_transform(files,True)
    def part(text,a,b):return text[text.index(f'L_{a:08X}:'):text.index(f'L_{b:08X}:')]
    s5=out['unit_0005.cpp'].decode();s8=files['unit_0008.cpp'].decode()
    bodies=''
    for name,s,a,b in [('caps',s5,0x1147e8,0x114a28),('fill',s5,0x114ccc,0x114f44),('strip',s8,0x123bd8,0x123f40)]:
        bodies+=f'void {name}(Cpu &c,unsigned depth){{\n'+part(s,a,b)+'}\n'
    fixture=(ROOT/'tests/wide_list_packets.cpp').read_text()
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);src=p/'packets.cpp';exe=p/'packets';src.write_text(fixture.replace('// PRODUCERS',bodies))
        cmd=[*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),str(ROOT/'native/at1_widescreen.cpp'),'-o',str(exe)]
        subprocess.run(cmd,check=True);subprocess.run([str(exe),str(elf)],check=True)
if __name__=='__main__':main()
