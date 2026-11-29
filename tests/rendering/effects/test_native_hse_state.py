
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os,subprocess,hashlib
from test_native_animation_timing import PakReader, root_files, ar, asset_registry, resource_profile
from test_native_animation_packets import test_real_b01_same_cel_packets as prepare_packets,ROOT,source_unit

def test_hse_state(tmp_path):
    prepare_packets(tmp_path)
    # Independently authenticated private TIM extraction, never a caller-provided raw directory.
    elf=Path(os.environ['AT1_ELF']).read_bytes()
    profile=resource_profile.load_profile();resource_profile.validate_elf(elf,profile)
    pak=PakReader(Path(os.environ['AT1_ANIMATION_PAK']))
    try:
        files=root_files(pak);base,size,directory=files['RPK.BIN'];assert not directory
        roots=ar.read_elf_index(elf,size)
        rows=[r for r in asset_registry.fp_tables(elf,roots,profile) if r[1].name=='fpack/B01.fp'];assert len(rows)==1
        _,root,_,_,members=rows[0];packed=pak.read(base+root.sector*2048,root.size)
        assert hashlib.sha256(packed).hexdigest()=='8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'
        names=[]
        for m in members:
            if m.name.endswith('.tim.lzr'):
                name=Path(m.name).name.removesuffix('.lzr');names.append(name)
                (tmp_path/name).write_bytes(ar.decompress_lzr(packed[m.sector*2048:m.sector*2048+m.size],maximum_size=1<<20))
        assert sorted(names)==[f'b01_{i:02d}.tim' for i in range(1,6)]
    finally:pak.close()
    source=(tmp_path/'packets.cpp').read_text().split('// Authored isolated fixture main.')[0]
    source=source.replace('namespace ps2 {void st128', 'namespace ps2 {void ld128(unsigned a,Reg128&v){v=load<Reg128>(a);}void st128')
    old='void unit_0003(Cpu&c,unsigned e,unsigned){if(e!=209&&e!=249&&e!=175&&e!=92&&e!=108)throw std::runtime_error("draw state boundary");c.pc=c.r[31].w[0];}'
    assert old in source
    source=source.replace(old,'void unit_0003(Cpu&,unsigned,unsigned);')
    source=source.replace('void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected packet flush");}',r'''
std::vector<unsigned char> captured;unsigned uploads=0,flushes=0;
void unit_0001(Cpu&c,unsigned e,unsigned){assert(e==259&&c.r[4].w[0]==0xae0000-5696);const unsigned at=0x1800000,end=ld32(c.r[4].w[0]);assert(end>=at&&end<=at+8192&&(end-at)%16==0);assert(captured.size()+end-at<=1u<<20);captured.insert(captured.end(),ram.begin()+at,ram.begin()+end);st32(c.r[4].w[0],at);st32(c.r[4].w[0]+48,0);++flushes;c.pc=c.r[31].w[0];}
void unit_008F(Cpu&c,unsigned e,unsigned){if(e==158){unsigned at=c.r[4].w[0],payload=c.r[5].w[0];assert(at>=0xae0000-5408+2662*320+208&&at<=0xae0000-5408+2666*320+208);assert((at-(0xae0000-5408+2662*320+208))%320==0);assert(payload==0x1600000+((at-(0xae0000-5408+2662*320+208))/320)*1024);assert(captured.size()+608<=1u<<20);assert((ld64(at+80)&0x7fff)==32);captured.insert(captured.end(),ram.begin()+at,ram.begin()+at+96);captured.insert(captured.end(),ram.begin()+payload,ram.begin()+payload+512);++uploads;}else if(e==253){assert(c.r[4].w[0]==ld32(0xae0000-5728)&&c.r[5].w[0]==0&&c.r[6].w[0]==0);}else if(e==132){assert(c.r[4].w[0]==0&&c.r[5].w[0]==0);}else throw std::runtime_error("unsupported DMA boundary");c.pc=c.r[31].w[0];}
void unit_0090(Cpu&c,unsigned e,unsigned){assert(e==314&&c.r[4].w[0]==0);c.pc=c.r[31].w[0];}
''')
    spans=[('touch',0x10c808,0x10c8a0,'4db8891497e7db2e7aee6be55954766e43930e8a38686559969b33ba973313d5'),('palette_bind',0x10cd80,0x10cf40,'640eadff0cca03c51eb44f6fc85b12cfb740535b55b9390fde8771fc9694d984'),('mark',0x10d908,0x10d980,'58e2d605f08407940fd839b182f3bc7863dd4ffcc5e4dc47296976190d9a863d'),('texflush',0x10de48,0x10ded4,'dfe5d8eb8e990a79a242242186dc114bc0aff84b754ac61c5e3cc37fd6cb0edd'),('texclut',0x10e194,0x10e264,'531f6ca6d77b6eb3a0ee58b697a87ac9bb5e7e81636cee166ee4f61dda5173b2'),('blend',0x10e6b8,0x10e79c,'9a5eded765be97928f5e943edfc47b747e82aa820e166686977e58c4d8625288'),('blend_wrapper',0x10ecdc,0x10ed04,'8d41ab5ce309031b069a9e27307d19ecbb29a12cffca6b9767fac0d5bc7c029d')]
    source+='namespace gen {\n'
    for name,a,b,digest in spans:source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0003.cpp','0003',a,b,digest).replace('void unit_0003(',f'void {name}(')
    source+='''void unit_0003(Cpu&c,unsigned e,unsigned d){switch(e){case61:touch(c,e,d);break;case108:palette_bind(c,e,d);break;case173:case175:mark(c,e,d);break;case199:texflush(c,e,d);break;case209:texclut(c,e,d);break;case229:blend(c,e,d);break;case249:blend_wrapper(c,e,d);break;default:throw std::runtime_error("unsupported resource allocation/service");}}\n}\n'''.replace('case','case ')
    compile_source_fixture(tmp_path, source, 'state')


def compile_source_fixture(tmp_path, source, name):
    if name == 'sequence':
        source += '#define AT1_HSE_SEQUENCE\n'
    source += (ROOT/'tests/rendering/effects/native_hse_state.cpp').read_text()
    cpp=tmp_path/(name+'.cpp');cpp.write_text(source);exe=tmp_path/name
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
