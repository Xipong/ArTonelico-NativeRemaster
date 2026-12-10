"""Execute pinned type25/cap/fill AOT packet producers, no GPU or game build."""
from pathlib import Path
import os,sys,tempfile
from shop_packet_sources import compile_and_run
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from ui_source_oracle import wide_features

def main(generated=None):
    def part(text,a,b):return text[text.index(f'L_{a:08X}:'):text.index(f'L_{b:08X}:')]
    elf=Path(os.environ['AT1_ELF'])
    files,out=wide_features(elf=elf)
    with tempfile.TemporaryDirectory() as tmp:
        s5=out['unit_0005.cpp'].decode();s8=files['unit_0008.cpp'].decode()
        bodies=''
        for name,s,a,b in [('caps',s5,0x1147e8,0x114a28),('fill',s5,0x114ccc,0x114f44),('strip',s8,0x123bd8,0x123f40)]:
            bodies+=f'void {name}(Cpu &c,unsigned depth){{\n'+part(s,a,b)+'}\n'
        fixture=(ROOT/'tests/wide_list_packets.cpp').read_text()
        compile_and_run(fixture.replace('// PRODUCERS',bodies), elf)

def test_wide_list_packets(wide_stage):
    main(wide_stage)

if __name__=='__main__':main()
