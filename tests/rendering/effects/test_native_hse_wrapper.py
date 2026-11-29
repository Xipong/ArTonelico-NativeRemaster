"""Pinned original wrapper routes real HSE, without assuming a camera identity."""
import os,subprocess
from pathlib import Path
from test_native_hse_state import test_hse_state as prepare_state,ROOT,source_unit

def replace_once(text, old, new):
    assert text.count(old)==1, f"source anchor count: {old[:80]}"
    return text.replace(old,new,1)

def test_hse_wrapper(tmp_path):
    prepare_state(tmp_path)
    source=(tmp_path/'state.cpp').read_text()
    assert source.count('// Private-input source-state fixture;')==1
    source=source.split('// Private-input source-state fixture;')[0]
    source=replace_once(source,'void initialize(Cpu&,unsigned,unsigned);','void draw(Cpu&,unsigned,unsigned);void initialize(Cpu&,unsigned,unsigned);')
    source=replace_once(source,'else advance(c,e,d);','else if(e==146)draw(c,e,d);else advance(c,e,d);')
    source+='''namespace gen {
void unit_001F(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported alternate object renderer");}
void unit_0081(Cpu&,unsigned,unsigned){throw std::runtime_error("unsupported nonzero wrapper state service");}
'''
    source+=source_unit(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_0036.cpp','0036',0x1db6e8,0x1db800,'c12eee9f37f8925da7b0df172e134d923fc5c8388d309b5581724ca9184bcce9')
    source+='}\n'
    main=(ROOT/'tests/rendering/effects/native_hse_state.cpp').read_text()
    # Preserve the existing real texture/parser/resource path, but replace the
    # manually assigned XY draw with the original enclosing object renderer.
    marker=' st16(object+14,224);st32(object+16,100);'
    assert marker in main
    main=replace_once(main,marker,marker+'''\n constexpr unsigned owner=object-16,vector=0x14000;
 auto f32=[](float value){std::uint32_t bits;std::memcpy(&bits,&value,4);return bits;};
 auto configure=[&](unsigned x,bool shifted){
  st64(owner+184,1ull<<48);st8(owner+135,128);st32(owner+176,0);st32(owner+180,0);
  st32(owner+1904,f32(float(x)-(shifted?10.0f:0.0f)));st32(owner+1908,f32(224.0f-(shifted?20.0f:0.0f)));st32(owner+1912,f32(100.0f-(shifted?30.0f:0.0f)));
  st32(owner+256,shifted?vector:0);st32(vector+32,f32(10));st32(vector+36,f32(20));st32(vector+40,f32(30));st32(vector+44,f32(1));
 };
 auto wrapper=[&](){set32(c.r[4],owner);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::unit_0036(c,334,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);};
 // Original visibility branches must not issue any draw/state service.
 configure(320,false);st64(owner+184,0);auto before=gen::captured;wrapper();assert(gen::captured==before);
 configure(320,false);st8(owner+135,0);wrapper();assert(gen::captured==before);
 // Unsupported alternate rendering and nonzero state services are not guessed.
 configure(320,false);st32(owner+180,1);bool refused=false;try{wrapper();}catch(const std::runtime_error&){refused=true;}assert(refused);set32(c.r[29],0x1f00000);
 configure(320,false);st32(owner+176,1);refused=false;try{wrapper();}catch(const std::runtime_error&){refused=true;}assert(refused);set32(c.r[29],0x1f00000);
 configure(320,false);st64(owner+184,(1ull<<48)|1);refused=false;try{wrapper();}catch(const std::runtime_error&){refused=true;}assert(refused);set32(c.r[29],0x1f00000);
''')
    old='  set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::draw(c,146,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);'
    assert old in main
    main=replace_once(main,old,'''  // Poison manual fields: only the actual wrapper can reconstruct the draw.
  st16(object+12,17);st16(object+14,19);st32(object+16,23);
  configure(x,x!=320);wrapper();assert(ld16(object+12)==x&&ld16(object+14)==224&&ld32(object+16)==100);''')
    old='  frames.push_back(gen::captured);'
    main=replace_once(main,old,'''  auto baseline_path=std::filesystem::path(argv[4])/("hse-"+std::to_string(x)+".gif");
  std::ifstream baseline_file(baseline_path,std::ios::binary);Bytes baseline{std::istreambuf_iterator<char>(baseline_file),{}};
  assert(baseline==gen::captured); // complete source stream, not only XY
'''+old)
    # New private files do not overwrite the independently produced oracle.
    main=replace_once(main,'("hse-"+std::to_string(x)+".gif");std::ofstream','("wrapper-"+std::to_string(x)+".gif");std::ofstream')
    source+=main
    cpp=tmp_path/'wrapper.cpp';cpp.write_text(source);exe=tmp_path/'wrapper'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests/rendering/effects'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),str(tmp_path/'B01_01INI.hse'),os.environ['AT1_ELF'],str(tmp_path),str(tmp_path)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
