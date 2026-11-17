"""Actual owner wrapper + original normal-PATH3 source with dormant observer."""
import os,subprocess,sys
from pathlib import Path
from test_native_hse_owner_hooks import test_hse_owner_hooks as prepare,ROOT,hooks
from test_native_hse_path3 import transform_path3
sys.path.insert(0,str(ROOT/'tools'))
import instrument_hse_dma_units as dma_hooks

def test_hse_dma_hooks(tmp_path):
    prepare(tmp_path)
    expected=[(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]
    s=transform_path3((tmp_path/'owner-hooks.cpp').read_text());once=hooks.replace_once
    for unit,(lo,hi,*_) in dma_hooks.SPANS.items():
        full=(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/unit).read_text();original=full[full.index(f'L_{lo:08X}:\n'):full.index(f'L_{hi:08X}:\n')]
        s=once(s,original,dma_hooks.transform_body(original,unit))
    for before,after in (('reset_begin','cancel_if_tracking'),('draw_begin','cancel_if_tracking'),('draw_admit','begin_after_admit'),('draw_complete','complete_after_receipt'),('draw_abort','abort_after_wrapper')):
        line=f'    ps2::at1_hse_owner_hooks::{before}(c);\n';s=once(s,line,line+f'    ps2::at1_hse_dma_hooks::{after}(c);\n')
    s='#include <cstdlib>\nnamespace ps2::ee::live {inline bool has_loaded_libraries(){const char*m=std::getenv("AT1_PRIVATE_HSE_DENY");return m&&m[0]==108;}}\n'+dma_hooks.HEADER+s
    production=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    observer=[line.strip() for line in production.splitlines() if 'at1_hse_dma_hooks::observe_dma(' in line]
    assert len(observer)==1
    s=once(s,'gen::captured.insert(gen::captured.end(),dma_bytes.begin(),dma_bytes.end());','')
    s=once(s,'assert(baseline==gen::captured);','gen::captured.insert(gen::captured.end(),dma_bytes.begin(),dma_bytes.end());assert(baseline==gen::captured);')
    s=once(s,'dma_bytes.insert(dma_bytes.end(),ram.begin()+at,ram.begin()+at+n);', '''const unsigned address=at;const auto*data=ram.data()+at;const std::size_t bytes=n;struct{unsigned chcr;}g_ch[3]{};const char*denied=std::getenv("AT1_PRIVATE_HSE_DENY");g_ch[2].chcr=denied&&denied[0]=='c'?261:257;
 '''+observer[0]+'''
 dma_bytes.insert(dma_bytes.end(),ram.begin()+at,ram.begin()+at+n);''')
    s=once(s,'assert(at1_hse_owner_hooks::take(receipt)==hook_on);', '''if(hook_on){assert(at1_hse_owner_hooks::have_receipt);receipt=at1_hse_owner_hooks::retained;}
  else assert(!at1_hse_owner_hooks::take(receipt));''')
    s=once(s,'assert(!at1_hse_owner_hooks::take(receipt));}', '''at1::hse_provisional_ranges::Batch early;early.count=55;assert(!at1_hse_dma_hooks::take(early)&&early.count==55);}''')
    marker='gen::unit_0001(c,259,0);assert(c.pc==saved_ra);'
    s=once(s,marker,marker+'''
  at1::hse_provisional_ranges::Batch batch;batch.count=55;const bool denied=std::getenv("AT1_PRIVATE_HSE_DENY")!=nullptr;assert(at1_hse_dma_hooks::take(batch)==(hook_on&&!denied));
  if(hook_on&&!denied){assert(batch.count==13);assert(!at1_hse_owner_hooks::take(receipt));}else assert(batch.count==55);if(denied)assert(at1_hse_owner_hooks::take(receipt));
  assert(!at1_hse_dma_hooks::take(batch));
''')
    s=once(s,'assert(baseline==gen::captured);','assert(baseline==gen::captured);if(denied){assert(!at1_hse_dma_hooks::active);return 0;}')
    # Final full streams remain the same independent oracle, and native copied
    # sprite packets are checked against a parser of the DMA-submitted bytes.
    s=once(s,'frames.push_back(gen::captured);', '''if(hook_on){std::size_t cursor=0,index=0;while(cursor<dma_bytes.size()){
   assert(dma_bytes.size()-cursor>=16);std::uint64_t lo,hi;std::memcpy(&lo,dma_bytes.data()+cursor,8);std::memcpy(&hi,dma_bytes.data()+cursor+8,8);
   const auto loops=lo&32767,flg=(lo>>58)&3,nreg=((lo>>60)&15)?((lo>>60)&15):16;assert(flg!=3);const auto words=flg==0?loops*nreg:flg==1?(loops*nreg+1)/2:loops;
   assert(words<=65536&&16+words*16<=dma_bytes.size()-cursor);if(lo==0x60bb400000008001ull){assert(hi==0xffffffffff434316ull&&words==6&&index<batch.count);assert(!std::memcmp(batch.sprites[index++].bytes.data(),dma_bytes.data()+cursor,112));}cursor+=16+words*16;}assert(index==13);}
 frames.push_back(gen::captured);''')
    s='#include "at1_owned_hse_ordered_replay.hpp"\n'+s
    s=once(s,'std::vector<Bytes> frames;','std::vector<Bytes> frames;std::vector<at1::hse_provisional_ranges::Batch> owned_batches;std::vector<Bytes> ordered_windows;std::vector<std::vector<unsigned>> ordered_sizes;')
    s=once(s,'frames.push_back(gen::captured);','if(hook_on){owned_batches.push_back(batch);ordered_windows.push_back(dma_bytes);ordered_sizes.push_back(dma_sizes);}frames.push_back(gen::captured);')
    marker='std::cout<<"owned midpoint equals complete source-state stream; fixed fixture generations only\\n";'
    s=once(s,marker,'''if(hook_on){
  assert(owned_batches.size()==3);at1::owned_hse_translation::Pair source_pair;
  for(unsigned n:{0u,2u}){Bytes sprites;for(unsigned i=0;i<13;++i)sprites.insert(sprites.end(),owned_batches[n].sprites[i].bytes.begin(),owned_batches[n].sprites[i].bytes.end());
   const auto id=owned_batches[n].identity;at1::owned_hse_translation::Frame f{{id.actor.epoch,1,1,id.actor.address,0x126328,0,0,0},1+n/2,1000000+n*1000000,1+n/2,std::move(sprites)};assert(source_pair.push(std::move(f))==(n==2));}
  Bytes replacement;assert(source_pair.sample(2000000,replacement));std::vector<at1::owned_hse_ordered_replay::Submission> views;std::size_t offset=0;
  for(auto size:ordered_sizes[0]){assert(size<=ordered_windows[0].size()-offset);views.emplace_back(ordered_windows[0].data()+offset,size);offset+=size;}assert(offset==ordered_windows[0].size());
  const auto before=ordered_windows[0];std::vector<Bytes> owned_replay;assert(at1::owned_hse_ordered_replay::replace(owned_batches[0],owned_batches[0].identity,views,replacement,owned_replay));
  Bytes result;for(const auto&v:owned_replay)result.insert(result.end(),v.begin(),v.end());assert(result==ordered_windows[1]&&ordered_windows[0]==before);
  for(const auto&b:owned_batches)for(unsigned i=0;i<13;++i){const auto&r=b.sprites[i];assert(r.submission_sequence>=1&&r.submission_sequence<=7&&r.submission_offset+112<=r.submission_bytes);}
 }
 '''+marker)
    cpp=tmp_path/'dma-hooks.cpp';cpp.write_text(s);exe=tmp_path/'dma-hooks'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    for active in (False,True):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'};env.pop('AT1_PRIVATE_HSE_HOOKS',None)
        if active:env['AT1_PRIVATE_HSE_HOOKS']='1'
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
        assert [(tmp_path/f'hse-{x}.gif').read_bytes() for x in (320,321,322)]==expected
    for denied in ('chain','live'):
        env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','AT1_PRIVATE_HSE_HOOKS':'1','AT1_PRIVATE_HSE_DENY':denied}
        subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env=env)
