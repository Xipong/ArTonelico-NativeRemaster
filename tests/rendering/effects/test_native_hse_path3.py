"""Actual source PATH3 submissions; controlled synchronous MMIO, no live ownership."""
import os, subprocess
from pathlib import Path
from test_native_hse_state import test_hse_state as prepare, ROOT, source_unit


def once(s, old, new):
    assert s.count(old) == 1, old[:100]
    return s.replace(old, new)


def transform_path3(s):
    s=once(s,'auto ld8(unsigned a)', '''unsigned dma_regs[9]{};std::vector<unsigned char> dma_bytes;unsigned dma_calls=0;enum class SourceKind{none,hse_packet,hse_palette};SourceKind source_kind=SourceKind::none;std::vector<SourceKind> dma_kinds;std::vector<unsigned> dma_sizes;
unsigned dma_read(unsigned a){assert(a==0x1000a000||a==0x1000a010||a==0x1000a020);return dma_regs[(a-0x1000a000)/4];}
void dma_write(unsigned a,unsigned v){assert(a==0x1000a000||a==0x1000a010||a==0x1000a020);dma_regs[(a-0x1000a000)/4]=v;if(a!=0x1000a000)return;
 assert(v==257&&source_kind!=SourceKind::none);assert(dma_regs[8]<=8192/16);unsigned at=dma_regs[4],n=dma_regs[8]*16;assert(n<=8192&&at%16==0&&at<=ram.size()&&n<=ram.size()-at);assert(dma_bytes.size()+n<=1u<<20);
 dma_bytes.insert(dma_bytes.end(),ram.begin()+at,ram.begin()+at+n);++dma_calls;dma_kinds.push_back(source_kind);dma_sizes.push_back(n);dma_regs[0]=0;dma_regs[8]=0;}
auto ld8(unsigned a)''')
    s=once(s,'auto ld32(unsigned a){return load<std::uint32_t>(a);}', 'auto ld32(unsigned a){return a>=0x10000000?dma_read(a):load<std::uint32_t>(a);}')
    s=once(s,'void st32(unsigned a,std::uint32_t v){store(a,v);}', 'void st32(unsigned a,std::uint32_t v){if(a>=0x10000000)dma_write(a,v);else store(a,v);}')
    begin=s.index('void unit_0001(Cpu&c,unsigned e,unsigned){assert(e==259')
    end=s.index('void unit_0090(',begin)
    s=s[:begin]+'''void unit_0001(Cpu&,unsigned,unsigned);void unit_008F(Cpu&,unsigned,unsigned);
void unit_008B(Cpu&c,unsigned e,unsigned){assert(e==123);c.pc=c.r[31].w[0];} // explicit sync service boundary
void unit_0091(Cpu&,unsigned,unsigned){throw std::runtime_error("DMA timeout");}
'''+s[end:]
    spans=[('0001','flush_source',0x10694c,0x106a0c,'05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be'),('008F','palette_source',0x33e340,0x33e4c0,'ec9a745ca128295827ee8243d00c592ab81afbee536c885c3fae2d3fc3eaaeba'),('008F','send_source',0x33f840,0x33f8b8,'6f6533aca1f9c1ef5c78bffc6ddf7436c49391bad88f906c2f447d61ae43935d'),('008F','wait_source',0x33f350,0x33f3c0,'cecdbf1c623e79aae285058b24f4412734d7e0bf3fc3f54dab221e346e8c1e12'),('008F','address_source',0x33f448,0x33f470,'f23f29a0c2d569c774f49fb01441cbfdd537a90332bf7a48b0eff387bb655de7')]
    extra='namespace gen {\n'
    for unit,name,a,b,d in spans:
        extra+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/f'unit_{unit}.cpp',unit,a,b,d).replace(f'void unit_{unit}(',f'void {name}(',1)
    extra+='''void unit_0001(Cpu&c,unsigned e,unsigned d){assert(e==259&&source_kind==SourceKind::none);source_kind=SourceKind::hse_packet;flush_source(c,e,d);source_kind=SourceKind::none;++flushes;}
void unit_008F(Cpu&c,unsigned e,unsigned d){switch(e){case 158:assert(source_kind==SourceKind::none);source_kind=SourceKind::hse_palette;palette_source(c,e,d);source_kind=SourceKind::none;++uploads;break;case 239:send_source(c,e,d);break;case 219:wait_source(c,e,d);break;case 227:address_source(c,e,d);break;
case 253:assert(c.r[4].w[0]==0x1000a000&&c.r[5].w[0]==0&&c.r[6].w[0]==0);c.pc=c.r[31].w[0];break;
case 132:assert(c.r[4].w[0]==0&&c.r[5].w[0]==0);c.pc=c.r[31].w[0];break;
default:throw std::runtime_error("unsupported DMA source service");}}
}\n'''
    s=once(s,'// Private-input source-state fixture;',extra+'// Private-input source-state fixture;')
    s=once(s,'gen::captured=uploads;gen::uploads=0;gen::flushes=0;', '''gen::captured=uploads;gen::uploads=0;gen::flushes=0;dma_bytes.clear();dma_calls=0;dma_kinds.clear();dma_sizes.clear();
 st32(0xae0000-5728,0x1000a000);st32(display+64,0);st32(display+100,0);st32(display+4,packets);
 for(unsigned i=0;i<2;++i){st32(0xa7ea70-32408+i*4,packets+i*8192);st32(0xa7ea70-32400+i*4,packets+i*8192);}''')
    s=once(s,'frames.push_back(gen::captured);','''gen::captured.insert(gen::captured.end(),dma_bytes.begin(),dma_bytes.end());
 assert(dma_calls==7&&gen::uploads==2&&gen::flushes==3);
 assert((dma_kinds==std::vector<SourceKind>{SourceKind::hse_packet,SourceKind::hse_palette,SourceKind::hse_palette,SourceKind::hse_packet,SourceKind::hse_palette,SourceKind::hse_palette,SourceKind::hse_packet}));
 assert(dma_sizes[1]==96&&dma_sizes[2]==512&&dma_sizes[4]==96&&dma_sizes[5]==512);
 frames.push_back(gen::captured);''')
    s=once(s,'using namespace ps2;assert(argc==5);', 'using namespace ps2;if(argc==2){source_kind=SourceKind::hse_packet;dma_write(0x1000a020,std::stoul(argv[1]));dma_write(0x1000a000,257);return 0;}assert(argc==5);')
    return s


def test_source_path3(tmp_path):
    prepare(tmp_path)
    expected = [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]
    s=(tmp_path/'state.cpp').read_text()
    s=transform_path3(s)
    cpp=tmp_path/'path3.cpp';cpp.write_text(s);exe=tmp_path/'path3'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]==expected
    for invalid_qwc in (513, 0x10000000):
        result=subprocess.run([str(exe),str(invalid_qwc)],capture_output=True,text=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
        assert result.returncode != 0 and 'dma_regs[8]<=8192/16' in result.stderr
