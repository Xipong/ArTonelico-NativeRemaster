"""Execute pinned type25/cap/fill AOT packet producers, no GPU or game build."""
from pathlib import Path
import os,sys,tempfile,subprocess,shlex
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_widescreen_units as wide

def main(generated=None):
    def part(text,a,b):return text[text.index(f'L_{a:08X}:'):text.index(f'L_{b:08X}:')]
    elf=Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp)
        if generated is None and os.environ.get('AT1_AOT_RECEIPT'):
            # --aot regenerates raw units. Reproduce the authenticated text
            # stage before checking the existing full-unit widescreen pins.
            import instrument_text_units as text_stage  # pyright: ignore[reportMissingImports]
            raw,generated=Path(os.environ['AT1_GENERATED']),p/'text-stage'
            text_stage.instrument(raw,generated,elf,text_stage.snapshot(raw,elf))
        elif generated is None:
            generated=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
        files={n:(generated/n).read_bytes() for n in wide.COMPOSITION_UNITS}
        out,_=wide.composition_transform(files,True)
        s5=out['unit_0005.cpp'].decode();s8=files['unit_0008.cpp'].decode()
        bodies=''
        for name,s,a,b in [('caps',s5,0x1147e8,0x114a28),('fill',s5,0x114ccc,0x114f44),('strip',s8,0x123bd8,0x123f40)]:
            bodies+=f'void {name}(Cpu &c,unsigned depth){{\n'+part(s,a,b)+'}\n'
        fixture=(ROOT/'tests/wide_list_packets.cpp').read_text()
        src=p/'packets.cpp';exe=p/'packets';src.write_text(fixture.replace('// PRODUCERS',bodies))
        cmd=[*shlex.split(os.environ.get('CXX','clang++')),'-std=c++20','-O1','-g','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),str(ROOT/'native/at1_widescreen.cpp'),'-o',str(exe)]
        subprocess.run(cmd,check=True);subprocess.run([str(exe),str(elf)],check=True)
def test_wide_list_packets(wide_stage):
    main(wide_stage)

if __name__=='__main__':main()
