"""Pinned original packet producers: category frames/icons/highlights/arrows.
CPU source fixture only; no game build, GPU output or performance claim.
"""
from pathlib import Path
import hashlib,os,re,shlex,subprocess,sys,tempfile
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_widescreen_units as wide

def main():
    src=Path(os.environ['AT1_WIDE_GENERATED']);elf=Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    files={n:(src/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    out,_=wide.composition_transform(files,True)
    for name in ('unit_0005.cpp','unit_0006.cpp'):
        assert wide.composition_original(name,out[name].decode())==files[name].decode()
    s4=(src/'unit_0004.cpp').read_text();s7=(src/'unit_0007.cpp').read_text()
    assert hashlib.sha256(s4.encode()).hexdigest()=='a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909'
    # Unit7 is shared with input instrumentation. This fixture requires the
    # canonical pristine/text-stage source, never a caller-supplied new pin.
    expected='18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6'
    assert hashlib.sha256(s7.encode()).hexdigest()==expected
    s5=out['unit_0005.cpp'].decode();s8=out['unit_0008.cpp'].decode()
    def part(s,a,b):return s[s.index(f'L_{a:08X}:'):s.index(f'L_{b:08X}:')]
    arrow=s4[s4.index('L_00113E98:'):].rsplit('\n}',2)[0]
    for e,pc in ((19,0x114720),(13,0x11449c),(3,0x114010),(2,0x114004)):
        arrow=arrow.replace(f'[[clang::musttail]] return unit_0005(c, {e}u, depth);',f'goto L_{pc:08X};')
    arrow+=part(s5,0x114000,0x114764)
    frame=s7[s7.index('L_0011FDD0:'):].rsplit('\n}',2)[0]
    for e,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',s8):
        frame=frame.replace(f'[[clang::musttail]] return unit_0008(c, {e}u, depth);',f'goto {label};')
    frame+=part(s8,0x120000,0x120f24)
    producers={'arrow':arrow,'frame':frame}
    for name,s,a,b in [('caps',s5,0x1147e8,0x114a28),('sprite_wrapper',s5,0x114a28,0x114a90),('fill',s5,0x114ccc,0x114f44),('fill_wrapper',s5,0x1158f0,0x115948),('strip',s8,0x123bd8,0x123f40),('rotate_x',s4,0x113784,0x1137bc),('rotate_y',s4,0x1137bc,0x1137f4)]:
        producers[name]=part(s,a,b)
    bodies=''.join(f'void {n}(Cpu &c,unsigned depth){{\n'+body+'}\n' for n,body in producers.items())
    # The native renderer owns projection now. Capture the actual result of
    # each adjacent observer without replacing the producer's store in RAM.
    ordinary=re.compile(r'(st64\((\(c\.r\[\d+\]\.w\[0\] \+ \d+u\)), (c\.r\[\d+\]\.d\[0\])\);\n    )'
                        r'\(void\)(ps2::at1_widescreen::session\(\)\.(?:party_panel_xyz|category_arrow_xyz)\([^;]+\));')
    bodies=ordinary.sub(r'\1category_observe(\2, \3, \4);', bodies)
    # The four completed-quad observations are inside a void production
    # method. Expose those exact results to the fixture in a private copy.
    native=(ROOT/'native/at1_widescreen.cpp').read_text()
    quad='(void)text_xyz(ld32(packet+offset));'
    assert native.count(quad)==1
    native='#include <cstdint>\nvoid category_observe(unsigned,std::uint64_t,std::uint64_t);\n'+native.replace(
        quad,'{ auto original=ld64(packet+offset); category_observe(packet+offset,original,'
             '(original & ~0xffffffffull) | text_xyz(ld32(packet+offset))); }')
    fixture=(ROOT/'tests/category_widescreen_packets.cpp').read_text().replace('// PRODUCERS',bodies)
    with tempfile.TemporaryDirectory() as d:
        p=Path(d);cpp=p/'category.cpp';exe=p/'category';cpp.write_text(fixture)
        flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
        traced=p/'at1_widescreen.cpp';traced.write_text(native)
        subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes',*flags,'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),str(traced),'-o',str(exe)],check=True)
        subprocess.run([str(exe),str(elf)],check=True)

def test_category_packets(wide_stage):
    main()

if __name__=='__main__':main()
