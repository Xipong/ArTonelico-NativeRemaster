// Executes generated code from the exact retail MPG upload. No source code or
// game bytes are embedded here; the Python driver reconstructs it privately.
#include "at1_vu_visibility.hpp"
#include "ps2/vu_ops.hpp"
#include <bit>
#include <iostream>
#include <stdexcept>
#include <vector>
void register_generated_vu();
namespace {
using at1::vu_visibility::Message;
std::vector<ps2::vu::Program> programs;
at1::vu_visibility::Sender sender;
std::uint8_t*current_memory=nullptr;
bool observe=false;
unsigned checks=0,clips=0,stores=0,kicks=0;
std::vector<Message> receipts;
void check(bool v){++checks;if(!v)throw std::runtime_error("retail VU visibility check "+std::to_string(checks));}
std::uint32_t bits(float f){return std::bit_cast<std::uint32_t>(f);}
struct Run {ps2::Vu0Regs regs{};std::array<std::uint8_t,16384>memory{};};
template<class T>void put(Run&r,unsigned q,unsigned offset,T v){std::memcpy(r.memory.data()+16*q+offset,&v,sizeof v);}
Run setup(float x,float y=0,float z=0){
    Run out;auto&r=out.regs;r.vf[0].w[3]=bits(1);
    r.vf[1].w[0]=r.vf[2].w[1]=r.vf[3].w[2]=bits(1);
    r.vf[4].w[0]=r.vf[4].w[1]=bits(2048);r.vf[4].w[3]=bits(1);
    r.vf[5].w[0]=r.vf[5].w[1]=r.vf[5].w[2]=bits(1);
    r.vf[7].w[0]=r.vf[7].w[1]=bits(2048);r.vf[7].w[2]=r.vf[7].w[3]=bits(1);
    r.vf[8].w[0]=bits(1.f/320);r.vf[8].w[1]=bits(1.f/224);
    put(out,10,0,std::uint32_t(384));
    put(out,8,0,std::uint64_t(2)|(1ull<<60));put(out,8,8,std::uint64_t(0xE));
    const std::uint64_t tag=(1ull<<46)|(4ull<<47)|(3ull<<60);
    put(out,9,4,std::uint32_t(tag>>32));put(out,9,8,std::uint64_t(0x512));
    put(out,128,0,std::uint32_t(0x8003));put(out,128,4,std::uint32_t(4));
    for(unsigned i=0;i<3;++i){
        put(out,130+4*i,0,bits(x+float(i)));put(out,130+4*i,4,bits(y+(i==1?20:0)));put(out,130+4*i,8,bits(z));
        put(out,131+4*i,8,bits(1));
    }
    return out;
}
void run(Run&state,bool enable){
    observe=enable;current_memory=state.memory.data();receipts.clear();clips=stores=kicks=0;
    sender.begin(true,0x220);
    for(const auto&p:programs)if(p.key==0x019f71ee8cd9ad13ull){p.function(state.regs,state.memory.data());sender.finish();return;}
    throw std::runtime_error("missing exact draw entry");
}
}
namespace ps2::vu {
void register_programs(const Program*p,std::uint32_t n){programs.assign(p,p+n);}
std::uint32_t top(){return 128;}
std::uint32_t itop(){return 0;}
void interpret(int,std::uint32_t){throw std::runtime_error("unexpected interpreter escape");}
void native_visibility_clip(const Vu0Regs&r){++clips;if(observe)sender.clip(r);}
void native_visibility_write(std::uint32_t a){if(observe)sender.write(a);}
void native_visibility_store(std::uint32_t a,const std::uint8_t*m){++stores;if(observe)sender.store(a,m);}
void kick(int unit,std::uint32_t first){
    ++kicks;check(unit==1&&first==512);Message m;
    if(observe && sender.seal(current_memory,first,13,m))receipts.push_back(m);
}
}
int main(){
    register_generated_vu();
    for(float x:{-390.f,-350.f,350.f,390.f}){
        auto original=setup(x),native=original;run(original,false);check(clips==3&&stores==3&&kicks==1);
        run(native,true);check(clips==3&&stores==3&&kicks==1);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);
        check(receipts.size()==1);check(at1::vu_visibility::valid_message(receipts[0]));
        check(receipts[0].allow_native[12]);
        check(!std::memcmp(receipts[0].stream.data(),native.memory.data()+512*16,13*16));
    }
    for(auto pos:std::array<std::array<float,3>,4>{{{500,0,0},{-500,0,0},{350,300,0},{100,0,0}}}){
        auto original=setup(pos[0],pos[1],pos[2]),native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    for(unsigned kind=0;kind<4;++kind){
        auto original=setup(350);
        if(kind==0)original.regs.vf[7].w[2]=bits(5);
        if(kind==1)original.regs.vf[7].w[0]=bits(2049);
        if(kind==2)original.regs.vf[7].w[3]=bits(-1);
        if(kind==3)original.regs.vf[8].w[0]=1;
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    for(unsigned kind=0;kind<4;++kind){
        auto original=setup(350);
        if(kind==0)put(original,9,8,std::uint64_t(0x555));
        if(kind==1)put(original,9,4,std::uint32_t(((1ull<<46)|(5ull<<47)|(3ull<<60))>>32));
        if(kind==2)put(original,9,4,std::uint32_t(((4ull<<47)|(3ull<<60))>>32));
        if(kind==3)put(original,9,8,std::uint64_t(0x412));
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    for(float x:{-4097.f,4097.f}){
        auto original=setup(x);original.regs.vf[8].w[0]=bits(1.f/4096);
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    for(float y:{-4097.f,4097.f}){
        auto original=setup(350,y);original.regs.vf[8].w[1]=bits(1.f/8192);
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    for(auto shape:std::array<std::array<float,2>,2>{{{200,160},{1100,1024}}}){
        auto original=setup(shape[0]);original.regs.vf[8].w[0]=bits(1.f/shape[1]);
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.empty());
    }
    {
        auto original=setup(350);original.regs.vf[7].w[3]=bits(2);original.regs.vf[8].w[0]=bits(1.f/160);
        auto native=original;run(original,false);run(native,true);
        check(!std::memcmp(&original.regs,&native.regs,sizeof original.regs));check(original.memory==native.memory);check(receipts.size()==1);
    }
    std::cout<<"retail VU source and native visibility: "<<checks<<" checks passed\n";
}
