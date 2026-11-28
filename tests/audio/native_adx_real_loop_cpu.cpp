// Private, single-track seam proof. Generated reference WAV lives only in tmp.
// Optional private-disc differential. No compressed/decoded media is exported.
#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("device byte");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("device halfword");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
}
#include "native_adx_real_aot.inc"
#include "native_lossless_music.hpp"
int main(int argc,char**argv)try {
 using namespace ps2;using namespace ps2::iop::native_music;
 auto check=[](bool ok,const char*why){if(!ok)throw std::runtime_error(why);};
 check(argc==3,"elf and temporary WAV required");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize,"ELF bounds");std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 unsigned frames,start,end;int h0,h1,h2,h3,coef0,coef1;std::string hex;
 check(bool(std::cin>>frames>>start>>end>>h0>>h1>>h2>>h3>>coef0>>coef1>>hex),"record");
 const unsigned blocks=(frames+31)/32;check(blocks>0&&blocks<=80000&&frames%32==0&&start%32==0&&end%32==0&&start<end&&end<=frames,"geometry");check(hex.size()==blocks*72,"payload bounds");
 constexpr unsigned input=0x1c00000,left=0x1000000,right=0x1600000,stack=0x1b00000,seed=stack+0x100;
 auto nib=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
 for(unsigned i=0;i<blocks*36;++i){auto a=nib(hex[i*2]),b=nib(hex[i*2+1]);check(a>=0&&b>=0,"hex");g_ram[input+i]=a*16+b;}
 std::memset(g_ram+left,0xcd,frames*2);std::memset(g_ram+right,0xdc,frames*2);std::memset(g_ram+stack,0,116);g_ram[seed]=g_ram[seed+1]=0;std::memcpy(g_ram+stack+112,&seed,4);
 Cpu initial{};initial.r[15].d[0]=input;initial.r[25].d[0]=left;initial.r[8].d[0]=right;initial.r[29].d[0]=stack;
 initial.r[13].sd[0]=h0;initial.r[10].sd[0]=h1;initial.r[14].sd[0]=h2;initial.r[16].sd[0]=h3;initial.r[19].sd[0]=coef0;initial.r[18].sd[0]=coef1;initial.budget=1000000000;initial.pc=0x3c0418;
 std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize),expected(kRamSize);std::vector<Cpu> states;states.reserve(blocks);auto original=initial;Cpu loop_history=initial;
 for(unsigned b=0;b<blocks;++b){if(b==start/32)loop_history=original;original_block::run(original);states.push_back(original);original.r[15].sd[0]+=18;}
 std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);auto native=initial;
 for(unsigned b=0;b<blocks;++b){check(at1_native_music::decode_adx_stereo_block(native),"declined real block");check(!std::memcmp(&native,&states[b],sizeof(Cpu)),"full CPU divergence");native.r[15].sd[0]+=18;}
 check(!std::memcmp(g_ram,expected.data(),kRamSize),"whole-track PCM/RAM divergence");
 auto sample=[&](unsigned channel,unsigned at){std::int16_t v;std::memcpy(&v,expected.data()+(channel?right:left)+at*2,2);return v;};
 // Replay the original boundary with saved loop-start prediction history.
 Cpu seam=states[end/32-1];seam.r[15].d[0]=input+start/32*36;seam.r[25].d[0]=stack+0x400;seam.r[8].d[0]=stack+0x500;
 for(unsigned r:{10u,13u,14u,16u})seam.r[r]=loop_history.r[r];
 std::memcpy(before.data(),g_ram,kRamSize);auto ref=seam;std::array<Cpu,2> seam_states;
 for(unsigned b=0;b<2;++b){original_block::run(ref);seam_states[b]=ref;ref.r[15].sd[0]+=18;}
 for(unsigned i=0;i<64;++i){std::int16_t l,r;std::memcpy(&l,g_ram+stack+0x400+i*2,2);std::memcpy(&r,g_ram+stack+0x500+i*2,2);check(l==sample(0,start+i)&&r==sample(1,start+i),"original loop-start PCM mismatch");}
 std::vector<std::uint8_t> seam_expected(g_ram,g_ram+kRamSize);std::memcpy(g_ram,before.data(),kRamSize);auto test=seam;
 for(unsigned b=0;b<2;++b){check(at1_native_music::decode_adx_stereo_block(test),"seam declined");check(!std::memcmp(&test,&seam_states[b],sizeof(Cpu)),"seam CPU mismatch");test.r[15].sd[0]+=18;}
 check(!std::memcmp(g_ram,seam_expected.data(),kRamSize),"seam RAM mismatch");
 std::memcpy(g_ram,before.data(),kRamSize);auto zero=seam;for(unsigned r:{10u,13u,14u,16u})zero.r[r].sd[0]=0;check(at1_native_music::decode_adx_stereo_block(zero),"zero control declined");
 const bool zero_changed=std::memcmp(g_ram+stack+0x400,seam_expected.data()+stack+0x400,64)||std::memcmp(g_ram+stack+0x500,seam_expected.data()+stack+0x500,64);
 // Exact reference generated from original decoded PCM, never a distributed asset.
 std::ofstream wav(argv[2],std::ios::binary);auto u16=[&](unsigned v){wav.put(v&255);wav.put((v>>8)&255);};auto u32=[&](unsigned v){u16(v);u16(v>>16);};
 wav.write("RIFF",4);u32(36+frames*4);wav.write("WAVEfmt ",8);u32(16);u16(1);u16(2);u32(48000);u32(192000);u16(4);u16(16);wav.write("data",4);u32(frames*4);
 for(unsigned i=0;i<frames;++i){u16(static_cast<std::uint16_t>(sample(0,i)));u16(static_cast<std::uint16_t>(sample(1,i)));}wav.close();check(bool(wav),"reference write failed");
 LosslessMusicCatalog catalog;check(catalog.add({0,85},argv[2],FrameLoop{start,end}),"catalog declined");std::array<std::int16_t,96> l,r;
 for(unsigned wrap=0;wrap<3;++wrap){check(catalog.replace({0,85},std::uint64_t(end)-32+std::uint64_t(wrap)*(end-start),l,r),"catalog seam declined");for(unsigned i=0;i<96;++i){auto at=i<32?end-32+i:start+i-32;check(l[i]==sample(0,at)&&r[i]==sample(1,at),"catalog seam PCM mismatch");}}
 std::cout<<"{\"member\":85,\"frames\":"<<frames<<",\"blocks\":"<<blocks<<",\"full_cpu_and_ram_equal\":true,\"saved_history_seam_equal\":true,\"catalog_seam_wraps\":3,\"zero_history_changed_seam\":"<<(zero_changed?"true":"false")<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
