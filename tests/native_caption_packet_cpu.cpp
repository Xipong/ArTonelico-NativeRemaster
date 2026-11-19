// Actual retail sprite/resource bodies; native sink is a controlled boundary.
#include "../native/at1_texture_labels.cpp"
#include "at1_system_menu.hpp"
#include "ps2/mmi.hpp"
#include <iostream>
#include <cstring>
#include <stdexcept>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};bool g_watch_on=false;
unsigned g_watch_base=0,g_watch_end=0,polls=0;
bool preempt(Cpu&){++polls;return false;}
void watch_hit(unsigned,unsigned,const char*){}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("slow byte read");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("slow half read");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("slow word read");}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("slow wide read");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("slow half store");}
void slow_st32(unsigned,std::uint32_t){throw std::runtime_error("slow word store");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("slow wide store");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
}
// Static-AOT fixture: no live DLL has been loaded. RAM packet owners still refuse.
namespace ps2::ee::live { bool has_loaded_libraries(){return false;} }
namespace ps2::at1_widescreen {
// The host observation return is a controlled boundary. Neither AOT body may
// write it to the source packet, including when it differs from the input.
unsigned shift=0;struct Session {
    std::uint64_t party_panel_xyz(const Cpu &,unsigned,std::uint64_t v){return v+shift;}
    void hud_panel_store(const Cpu &,unsigned,unsigned,std::uint64_t){} // no window HUD in this fixture
};
Session &session(){static Session s;return s;}
}
// This leaf fixture has no active System page; its canonical UI observer is inert.
namespace ps2::at1_system_menu { void observe_root_sprite(Cpu &,const PageBinding &){} }
constexpr ps2::at1_system_menu::PageBinding at1_system_page_binding{};
#include "caption_packet_aot.inc"
namespace {
unsigned submits=0;bool reject=false;at1::native_ui::Canvas last;
bool submit(const at1::native_ui::Canvas &c){if(!at1::native_ui::valid(c))throw std::runtime_error("invalid canvas");++submits;last=c;return !reject;}
template<class T>void put(unsigned p,T v){ps2::store(ps2::g_ram+p,v);}
}
int main(int argc,char **argv){try{
 using namespace ps2;using namespace at1_texture_labels;unsigned checks=0,cases=0,accepted=0;
 auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("caption packet check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==3);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);std::string error;
 check(load_catalog(argv[2],at1_texture_label_binding,error));at1::native_ui::install(submit,nullptr);
 const unsigned outer=0x1800000,ctx=0x1700000,base=0x1600000;
 put(0x56e288,0x3f800000u);put(0x56e28c,0x3f800000u);put(0xa7a778,0x3f80000080808080ull);put(0xa7a798,0x1234u);
 put(outer+2216,std::uint64_t(0x1163f4));put(outer+2256,std::uint64_t(0x11907c));
 std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
 for(unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u}){
  const bool command=widget==0x4a39a8;const unsigned count=command?10:8;
  put(outer+2272,std::uint64_t(command?0x2ba510:0x2b8d70));put(outer+(command?2312:2296),std::uint64_t(command?0x1cf1d0:0x2b9264));
  for(unsigned i=0;i<count;++i)for(unsigned mode=0;mode<6;++mode){
   ++cases;at1_widescreen::shift=mode==5 ? 16:0;put(widget+8,std::uint16_t(i));const unsigned sprite=ld32(widget)+20*i;
   const unsigned slot=0xadeae0+unsigned(ld16(sprite))*320;
   put(slot,std::int32_t(64));put(slot+16,std::uint16_t(0));put(slot+26,std::uint16_t(64));
   put(slot+32,0x123400ull|(mode==2 ? (1ull<<61):0));
   put(ctx,base+(mode==1 ? 16:0));put(ctx+4,base);put(ctx+48,std::uint32_t(mode==1));put(ctx+64,0u);put(ctx+100,0);
   put(outer-16,std::uint64_t(0x118b90));put(at1_texture_label_binding.global_pointer-17172,100u);
   Cpu c{};c.budget=mode==4 ? -1:100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
   c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=ctx;
   c.r[22].d[0]=1828*16;c.r[30].d[0]=1924*16;
   c.r[4].d[0]=ctx;c.r[5].d[0]=sprite;c.r[6].d[0]=c.r[22].d[0]+std::int16_t(ld16(widget+4))*16;c.r[7].d[0]=c.r[30].d[0]+std::int16_t(ld16(widget+6))*16;
   c.r[2].d[1]=0xabcdef0123456789;c.r[15].d[1]=0x123456789abcdef;
   std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::run_original(original);std::memcpy(expected.data(),g_ram,kRamSize);
   check(ld32(at1_texture_label_binding.global_pointer-17172)==102); // actual 10d908 residency owner ran
   const auto packet=ld32(ctx)-80;std::array<std::uint64_t,10> words{};std::memcpy(words.data(),g_ram+packet,80);
   check((words[6]&65535)==c.r[6].d[0] && (words[8]&65535)==c.r[6].d[0]+ld16(sprite+10)*16u);
   std::memcpy(g_ram,before.data(),kRamSize);auto native=c;const auto old_submits=submits;reject=mode==3;caption_aot::run_native(native);reject=false;
   check(!std::memcmp(&original,&native,sizeof c));const bool consumed=packet_contract_verified && (mode==0 || mode==5);
   if(consumed){++accepted;ps2::store(expected.data()+ctx,base);ps2::store(expected.data()+ctx+48,0u);
    check(submits==old_submits+1 && last.textured_state);check(last.texture_tail.tex0==words[3] && last.texture_tail.rgbaq==words[4]);
    check(last.texture_tail.uv0==words[5] && last.texture_tail.uv1==words[7] && last.texture_tail.xyz0==words[6] && last.texture_tail.xyz1==words[8]);
   }else check(submits==old_submits+unsigned(packet_contract_verified && mode==3));
   check(!std::memcmp(expected.data(),g_ram,kRamSize));check(ld32(at1_texture_label_binding.global_pointer-17172)==102);
  }
 }
 check(accepted==(packet_contract_verified ? 52u : 0u));std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"accepted\":"<<accepted<<",\"actual_resource_accounting\":true,\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
