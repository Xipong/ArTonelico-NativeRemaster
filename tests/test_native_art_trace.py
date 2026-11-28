"""Bounded read-only composition diagnostics. No game, GPU, desktop or input."""
from pathlib import Path
import hashlib,json,os,shlex,shutil,subprocess
import pytest
import test_native_battle_target_pointer as retail
P=Path(__file__).resolve().parents[1]
R=P/'upstream/runtime'
def compiler(platform):
 if platform=='windows':
  cxx=os.environ.get('WINDOWS_CXX');python=os.environ.get('WINDOWS_PYTHON')
  if not cxx or not python or not Path(cxx).is_file() or not Path(python).is_file() or not shutil.which('wslpath'):
   pytest.skip('requires WINDOWS_CXX, WINDOWS_PYTHON and Windows/WSL interop')
  return [cxx]
 cxx=shlex.split(os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++') or '')
 if not cxx:pytest.skip('requires a C++20 compiler')
 return cxx
def win(p):return subprocess.check_output(['wslpath','-w',str(p)],text=True).strip()
def run(args,**kw):
 p=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=120,**kw)
 assert p.returncode==0,p.stdout+p.stderr
 return p
def observer():
 s=(P/'native/at1_desktop_pointer.cpp').read_text()
 return s[s.index('bool range('):s.index('bool same_choice(')]
def gs_observer():
 s=(R/'runtime/src/gs/gs.cpp').read_text()
 return s[s.index('void raw_draw('):s.index('void observe_draw(')]
HEAD='''#include "at1_desktop_pointer.hpp"
#include "at1_bounded_jsonl_sink.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/memory.hpp"
#include "gs.hpp"
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>
#include <iostream>
using ps2::Cpu;using ps2::gs::State;using ps2::kScratchpadBase;using ps2::kScratchpadSize;
'''
@pytest.mark.parametrize('platform',['linux','windows'])
def test_readonly_writer_guards_and_exact_gs_fields(platform,tmp_path):
 cxx=compiler(platform)
 obj=tmp_path/('art-'+platform);obj.mkdir()
 out=tmp_path;cpp=obj/'observer.cpp';exe=obj/('observer.exe' if platform=='windows' else 'observer')
 cpp.write_text(HEAD+'namespace diag {\n'+observer()+gs_observer()+'}\n'+r'''
int main(int argc,char**argv){
 if(argc!=2)return 2;
 std::vector<unsigned char> ram(ps2::kRamSize),scratch(ps2::kScratchpadSize);Cpu c{};
 auto word=[&](unsigned p,unsigned value){std::memcpy(ram.data()+p,&value,4);};
 word(0x128728,0x25ce0001);c.r[12].w[0]=0x200000;c.r[16].w[0]=0x210000;
 c.r[29].w[0]=0x220000;c.r[19].w[0]=0x230000;word(0x210000,0x200000+112);
 const auto mode=std::string(argv[1]);
 if(mode=="scratch"){
  std::memcpy(scratch.data()+0x1090,ram.data()+0x200000,112);
  c.r[12].w[0]=ps2::kScratchpadBase+0x1090;word(0x210000,c.r[12].w[0]+112);
  if(!diag::art_packet_memory(ram,scratch,ps2::kScratchpadBase+ps2::kScratchpadSize-8,112).empty())return 5;
  if(!diag::art_packet_memory(ram,scratch,ps2::kScratchpadBase+ps2::kScratchpadSize,112).empty())return 6;
 }
 const auto before=ram,before_scratch=scratch;const auto cpu=c;
 const auto row=diag::art_trace_row(c,ram,42,1,scratch);
 if(mode=="limit")for(unsigned i=0;i<4100;++i)diag::art_trace_body(c,ram,42,scratch);
 else {diag::art_trace_body(c,ram,41,scratch);diag::art_trace_body(c,ram,42,scratch);if(mode!="session_exit")diag::art_trace_body(c,ram,43,scratch);}
 if(ram!=before||scratch!=before_scratch||std::memcmp(&cpu,&c,sizeof c))return 3;
 State s{};s.ctx[0].xyoffset=0x123456789abcdef0ull;s.ctx[0].scissor=0x1020304050607080ull;
 s.queue[0].x=456;s.queue[0].y=789;s.queue[0].z=0xabcdef;s.queue[0].u=128;s.queue[0].v=256;
 s.queue[0].r=12;s.queue[0].g=34;s.queue[0].b=56;s.queue[0].a=78;s.queue[0].s=1.25f;s.queue[0].t=2.5f;s.queue[0].q=1.f;
 const auto state=s;diag::raw_draw(s,0x100,1,900,7);
 if(std::memcmp(&state,&s,sizeof s))return 4;
 // Wrapping stack addresses and corrupt source must not read unrelated low RAM.
 c.r[29].w[0]=0xfffffff0;word(0x128728,0);
 const auto corrupt=diag::art_trace_row(c,ram,42,2);
 std::cout<<row<<'\n'<<corrupt<<'\n'<<std::flush;
 if(mode=="session_exit"){diag::art_trace_finish();std::fflush(nullptr);std::_Exit(0);}
 return 0;
}
''')
 includes=[P/'native',R/'runtime/include',R/'runtime/src/gs']
 if platform=='linux':run([*cxx,'-std=c++20','-O2','-Wall','-Wextra','-Werror',*[f'-I{x}' for x in includes],P/'native/at1_battle_pointer.cpp',cpp,'-o',exe])
 else:
  run([*cxx,'-std=c++20','-O2','-static','-Wall','-Wextra','-Werror',*[f'-I{win(x)}' for x in includes],win(P/'native/at1_battle_pointer.cpp'),win(cpp),'-o',win(exe)])
  exe.chmod(0o755)
 results=[]
 for mode in ('disabled','invalid','range','exists','limit','scratch','session_exit'):
  target=obj/(mode+'.jsonl')
  if mode=='exists':target.write_bytes(b'PROTECTED ORIGINAL\n')
  config={}
  if mode!='disabled':config={'PS2_AT1_ART_TRACE':win(target) if platform=='windows' else str(target),'PS2_AT1_ART_TRACE_FRAMES':'42:42' if mode!='invalid' else '42:41'}
  if platform=='linux':
   env={k:v for k,v in os.environ.items() if not k.startswith('PS2_AT1_ART_TRACE')};env.update(config);p=run([exe,mode],env=env)
  else:
   code='import os,subprocess,sys,json; e={k:v for k,v in os.environ.items() if not k.startswith("PS2_AT1_ART_TRACE")};e.update(json.loads(sys.argv[3]));p=subprocess.run([sys.argv[1],sys.argv[2]],env=e,capture_output=True,text=True,creationflags=0x08000000);print(p.stdout,end="");print(p.stderr,end="",file=sys.stderr);sys.exit(p.returncode)'
   p=run([os.environ['WINDOWS_PYTHON'],'-B','-c',code,win(exe),mode,json.dumps(config)])
  rows=[json.loads(line) for line in p.stdout.splitlines()]
  assert rows[0]['packet_status']=='candidate' and rows[0]['projected_matches'] and not rows[0]['emission_certificate']
  assert rows[1]['packet_status']=='unsupported_source' and rows[1]['saved_returns']==[None]*3
  assert rows[1]['projected_hex']==''
  gs=[json.loads(x.removeprefix('[gs-raw] ')) for x in p.stderr.splitlines() if x.startswith('[gs-raw] ')]
  assert len(gs)==1 and gs[0]['render_frame']==900 and gs[0]['primitive']==7 and gs[0]['admitted_by_draw_filter']
  assert gs[0]['xyoffset']==0x123456789abcdef0 and gs[0]['scissor']==0x1020304050607080
  assert gs[0]['vertices'][0]==dict(xyz=[456,789,0xabcdef],uv=[128,256],rgba=[12,34,56,78],stq_bits=[0x3fa00000,0x40200000,0x3f800000],fog=0)
  saved=[]
  if mode in ('disabled','invalid'):assert not target.exists()
  elif mode=='exists':assert target.read_bytes()==b'PROTECTED ORIGINAL\n' and 'cannot create exclusive output' in p.stderr
  else:
   saved=[json.loads(x) for x in target.read_text().splitlines()]
   expected=4096 if mode=='limit' else 1
   assert len(saved)==expected+2 and saved[-1]['records']==expected and not saved[-1]['coverage_complete']
   assert saved[-1]['reason']==('record_limit' if mode=='limit' else 'session_end' if mode=='session_exit' else 'frame_interval_end')
   if mode=='scratch':assert saved[1]['packet']>=0x70000000 and saved[1]['packet_status']=='candidate'
  results.append(dict(mode=mode,status='passed',saved_records=len(saved)))
 (out/(platform+'-art-trace.json')).write_text(json.dumps(dict(status='passed',scope='CPU-only real production read-only diagnostic functions; controlled RAM, not scene acceptance',cases=results,gs=gs[0],source_sha256=hashlib.sha256(observer().encode()).hexdigest(),gs_source_sha256=hashlib.sha256(gs_observer().encode()).hexdigest()),indent=2)+'\n')

def test_actual_retail_projector_packets_and_cull(tmp_path):
 if not retail.ELF.is_file() or not retail.G.is_dir():
  pytest.skip('requires exact retail ELF and authenticated battle AOT predecessor')
 cxx=compiler('linux')
 obj=tmp_path/'art-retail';obj.mkdir();out=tmp_path
 source=retail.build_source()
 needle='if(seam==bp::Seam::body_drawn){if(bridge.body_draw('
 assert source.count(needle)==1
 source=source.replace(needle,'if(seam==bp::Seam::body_drawn){raw_observe(c);if(bridge.body_draw(')
 signature='void render_target(unsigned actor=E2,bool capture=true,unsigned output=0x620000){'
 assert source.count(signature)==1
 source=source.replace(signature,'void render_target(unsigned actor=E2,bool capture=true,unsigned output=0x620000,float px=300,float py=100){')
 source=source.replace('1728+300);float_at(CTX+144+52,1824+100);','1728+px);float_at(CTX+144+52,1824+py);')
 source=source.replace('check(done==capture,"missing body must not reuse prior snapshot");','(void)done;').replace('if(capture)check(snapshot.body_count==1','if(done)check(snapshot.body_count==1')
 source=source.replace('void target_observe(Cpu &c,bp::Seam seam){','void raw_observe(const Cpu&);\nvoid target_observe(Cpu &c,bp::Seam seam){')
 observer_code='namespace diag {\n'+observer()+'}\n'+r'''
void raw_observe(const Cpu &c){const auto cpu=c;const auto ram=std::vector<unsigned char>(g_ram,g_ram+kRamSize);
 std::cout<<"ROW "<<diag::art_trace_row(c,std::span<const unsigned char>(g_ram,kRamSize),42,1)<<'\n';
 check(std::memcmp(&cpu,&c,sizeof c)==0,"diagnostic changed CPU");check(std::equal(ram.begin(),ram.end(),g_ram),"diagnostic changed RAM");}
'''
 main=r'''
int main(int argc,char**argv){try{check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);bp::set_hooks({target_observe,target_pressed});
 for(int i=0;i<3;++i){target_fixture();render_target(E2,true,0x620000,300,i==0?100:i==1?430:600);}return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''
 source=HEAD+source[:source.rindex('int main(')]+observer_code+main
 cpp=obj/'retail.cpp';cpp.write_text(source);exe=obj/'retail'
 run([*cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-I'+str(P/'native'),'-I'+str(R/'runtime/include'),'-I'+str(R/'runtime/src/gs'),P/'native/at1_battle_pointer.cpp',cpp,'-o',exe])
 p=run([exe,retail.ELF]);rows=[json.loads(x.removeprefix('ROW ')) for x in p.stdout.splitlines() if x.startswith('ROW ')]
 assert len(rows)==3 and all(x['source_word_ok'] for x in rows)
 assert rows[0]['packet_status']=='candidate' and rows[1]['packet_status']=='candidate' and rows[2]['packet_status']=='no_packet'
 assert all(not x['emission_certificate'] for x in rows) and rows[2]['projector_result']==-1
 def ys(row):
  import struct
  b=bytes.fromhex(row['packet_hex']);return [struct.unpack_from('<i',b,68+32*i)[0]/16-1824 for i in range(2 if len(b)==112 else 4)]
 assert max(ys(rows[0]))<448 and max(ys(rows[1]))>448
 (out/'retail-art-trace.json').write_text(json.dumps(dict(status='passed',scope='Exact-retail native producer CPU fixture; NOT actual scene/GS acceptance',cpu_ram_unchanged=True,elf_sha256=hashlib.sha256(retail.ELF.read_bytes()).hexdigest(),rows=rows,observer_sha256=hashlib.sha256(observer().encode()).hexdigest()),indent=2)+'\n')
