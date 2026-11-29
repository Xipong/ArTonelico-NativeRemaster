"""Source append ranges are narrower than an HSE PATH3 flush."""
import os,subprocess
from test_native_hse_path3 import test_source_path3 as prepare, ROOT, once


def test_source_append_ranges(tmp_path):
    prepare(tmp_path)
    expected=[(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]
    s=(tmp_path/'path3.cpp').read_text()
    s=once(s,'unsigned dma_regs[9]{};', '''struct AppendRange{unsigned address,owner;std::uint64_t generation;};
std::vector<AppendRange> awaiting;std::vector<std::size_t> owned_offsets;AppendRange pending{};bool appending=false;std::uint64_t range_generation=0;
void append_begin(Cpu&c){assert(!appending&&awaiting.size()<64);const unsigned at=c.r[13].w[0],display=c.r[16].w[0],owner=c.r[18].w[0];
 assert(at%16==0&&at<=ram.size()&&112<=ram.size()-at&&display==0xae0000-5696&&load<unsigned>(display)==at&&owner==0x13000&&range_generation);
 for(const auto&r:awaiting)assert(at+112<=r.address||r.address+112<=at);
 pending={at,owner,range_generation};appending=true;}
void append_complete(Cpu&c){assert(appending&&pending.owner==c.r[18].w[0]&&pending.generation==range_generation);
 assert(load<unsigned>(0xae0000-5696)==pending.address+112);assert(load<std::uint64_t>(pending.address)==0x60bb400000008001ull&&load<std::uint64_t>(pending.address+8)==0xffffffffff434316ull);
 awaiting.push_back(pending);appending=false;}
unsigned dma_regs[9]{};''')
    s=once(s,'dma_bytes.insert(dma_bytes.end(),ram.begin()+at,ram.begin()+at+n);', '''assert(!appending);
 for(auto it=awaiting.begin();it!=awaiting.end();){const auto&r=*it;const bool intersects=r.address<at+n&&at<r.address+112;
 if(!intersects){++it;continue;}assert(source_kind==SourceKind::hse_packet&&r.address>=at&&112<=at+n-r.address&&r.generation==range_generation);
 owned_offsets.push_back(dma_bytes.size()+r.address-at);it=awaiting.erase(it);}
 dma_bytes.insert(dma_bytes.end(),ram.begin()+at,ram.begin()+at+n);''')
    s=once(s,'L_00126790:\n','L_00126790:\n    append_begin(c);\n')
    s=once(s,'L_00126ABC:\n','L_00126ABC:\n    throw std::runtime_error("rotated append outside rigid sprite scope");\n')
    s=once(s,'L_00126EA0:\n','L_00126EA0:\n    append_complete(c);\n')
    s=once(s,'dma_bytes.clear();dma_calls=0;dma_kinds.clear();dma_sizes.clear();','dma_bytes.clear();dma_calls=0;dma_kinds.clear();dma_sizes.clear();assert(awaiting.empty()&&!appending);owned_offsets.clear();range_generation=gen::actor_generation;')
    s=once(s,'frames.push_back(gen::captured);','''assert(awaiting.empty()&&!appending&&owned_offsets.size()==13);
 std::vector<std::size_t> parsed;std::size_t cursor=0;while(cursor<dma_bytes.size()){
 assert(dma_bytes.size()-cursor>=16);std::uint64_t lo,hi;std::memcpy(&lo,dma_bytes.data()+cursor,8);std::memcpy(&hi,dma_bytes.data()+cursor+8,8);
 const auto loops=lo&32767,flg=(lo>>58)&3,nreg=((lo>>60)&15)?((lo>>60)&15):16;assert(flg!=3);const auto words=flg==0?loops*nreg:flg==1?(loops*nreg+1)/2:loops;
 assert(words<=8192&&16+words*16<=dma_bytes.size()-cursor);if(lo==0x60bb400000008001ull){assert(hi==0xffffffffff434316ull&&words==6);parsed.push_back(cursor);}cursor+=16+words*16;}
 assert(parsed==owned_offsets); // Adjacent state and palette commands are not actor-owned.
 assert(owned_offsets.size()*112<dma_bytes.size());frames.push_back(gen::captured);''')
    s=once(s,'using namespace ps2;if(argc==2)', r'''using namespace ps2;if(argc==3){
 Cpu c{};constexpr unsigned at=0x1800000,display=0xae0000-5696;range_generation=1;set32(c.r[13],at);set32(c.r[16],display);set32(c.r[18],0x13000);store(display,at);source_kind=SourceKind::hse_packet;
 const std::string mode=argv[2];if(mode=="capacity")awaiting.assign(64,{at+4096,0x13000,1});append_begin(c);
 if(mode!="unfinished"){store(display,at+112);store<std::uint64_t>(at,0x60bb400000008001ull);store<std::uint64_t>(at+8,0xffffffffff434316ull);append_complete(c);}
 if(mode=="overlap"){store(display,at);append_begin(c);}if(mode=="stale")++range_generation;if(mode=="palette")source_kind=SourceKind::hse_palette;
 dma_write(0x1000a010,mode=="partial"?at+16:at);dma_write(0x1000a020,mode=="partial"?6:7);dma_write(0x1000a000,257);return 0;
 }if(argc==2)''')
    cpp=tmp_path/'ranges.cpp';cpp.write_text(s);exe=tmp_path/'ranges'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    assert [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]==expected
    guards={'unfinished':'!appending','partial':'r.address>=at','stale':'r.generation==range_generation','palette':'source_kind==SourceKind::hse_packet','overlap':'r.address+112<=at','capacity':'awaiting.size()<64'}
    for mode,guard in guards.items():
        result=subprocess.run([str(exe),'--range-negative',mode],capture_output=True,text=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
        assert result.returncode != 0 and guard in result.stderr, (mode,result.returncode,result.stderr)
