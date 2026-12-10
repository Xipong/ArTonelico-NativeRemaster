"""Original preview camera is unchanged by native presentation observations."""
from pathlib import Path
import hashlib,os,sys
from shop_packet_sources import compile_and_run
ROOT=Path(__file__).resolve().parents[1]
def main():
 from ui_source_oracle import wide_features
 elf=Path(os.environ['AT1_ELF'])
 raw,out=wide_features(elf=elf)
 s={}
 def part(n,a,b):return s[n][s[n].index(f'L_{a:08X}:'):s[n].index(f'L_{b:08X}:')]
 specs=[('identity','0090',0x341f68,0x341f90),('multiply','0090',0x341c70,0x341cb8),('projection','0090',0x342450,0x342788),('camera','000B',0x12c8b8,0x12c970)]
 s['0090']=out['unit_0090.cpp'].decode();s['000B']=raw['unit_000B.cpp'].decode()
 bodies=''
 for name,n,a,b in specs:bodies+=f'void {name}(Cpu&c,unsigned depth){{\n'+part(n,a,b)+'}\n'
 text=(ROOT/'tests/shop_preview_projection.cpp').read_text().replace('// PRODUCERS',bodies)
 compile_and_run(text, elf)


def test_shop_preview_projection(wide_stage):
    main()


if __name__=='__main__':main()
