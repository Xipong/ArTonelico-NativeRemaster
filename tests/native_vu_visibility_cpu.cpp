#include "at1_vu_visibility.hpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <source_location>
#include <vector>
using namespace at1::vu_visibility;
unsigned checks=0;
void check(bool value,std::source_location loc=std::source_location::current()){++checks;if(!value)throw std::runtime_error("native VU visibility check "+std::to_string(checks)+" line "+std::to_string(loc.line()));}
template<class T>void put(std::array<std::uint8_t,16384>&m,unsigned at,T v){std::memcpy(m.data()+at,&v,sizeof v);}
std::uint32_t bits(float x){return std::bit_cast<std::uint32_t>(x);}
std::uint32_t source_clip(const ps2::Vu0Regs&r){
    unsigned v=0;const auto lim=ps2::fp::key(r.vf[7].w[3]&ps2::fp::kAbs);
    for(unsigned i=0;i<3;++i){const auto x=ps2::fp::key(r.vf[19].w[i]);if(x>lim)v|=1u<<(i*2);if(x< -lim)v|=2u<<(i*2);}
    return ((r.clip<<6)|v)&0xffffffu;
}
struct Fixture {
    Sender sender;ps2::Vu0Regs regs{};std::array<std::uint8_t,16384>mem{};unsigned first=0;
    void start(float x=1.1f,float y=0,float z=0,unsigned offset=0,bool auth=true,unsigned entry=0x220){
        first=offset;mem.fill(0);regs={};regs.vf[7].w[0]=bits(2048);regs.vf[8].w[0]=bits(1.f/320);regs.vf[7].w[3]=bits(1);regs.vf[19].w[0]=bits(x);regs.vf[19].w[1]=bits(y);regs.vf[19].w[2]=bits(z);
        sender.begin(auth,entry);
        put(mem,first*16,std::uint64_t(3)|32768ull|(1ull<<46)|(4ull<<47)|(3ull<<60));put(mem,first*16+8,std::uint64_t(0x512));
    }
    unsigned address(unsigned i)const{return ((first+3+3*i)%kMaxQwc)*16;}
    void vertex(unsigned i){
        const auto before=regs;sender.clip(regs);check(!std::memcmp(&before,&regs,sizeof regs));
        regs.clip=source_clip(regs);const auto at=address(i);
        sender.write(at);
        put(mem,at,100u+i);put(mem,at+4,200u+i);put(mem,at+8,300u+i);put(mem,at+12,32767u+unsigned((regs.clip&0x3ffff)!=0));
        const auto original=mem;sender.store(at,mem.data());check(mem==original);
    }
    bool seal(Message&m){const auto original=mem;const auto ok=sender.seal(mem.data(),first,10,m);check(mem==original);return ok;}
};
int main(int argc,char**argv){
    Fixture f;Message m;
    for(float x:{-1.25f,-1.1f,1.1f,1.25f}){
        f.start(x);for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));check(valid_message(m));check(m.allow_native[9]&& !m.allow_native[3]&&!m.allow_native[6]);check(!std::memcmp(m.stream.data(),f.mem.data(),160));
    }
    for(auto xyz:std::array<std::array<float,3>,6>{{{2,0,0},{-2,0,0},{1.1f,2,0},{1.1f,0,2},{0.5f,0,0},{1.1f,0,-2}}}){
        f.start(xyz[0],xyz[1],xyz[2]);for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    }
    f.start(1.1f,0,0,1019);for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));check(valid_message(m));check(m.allow_native[9]);
    f.start();for(unsigned i=0;i<3;++i)f.vertex(i);f.mem[f.address(2)]^=1;check(!f.seal(m));
    f.start();f.vertex(0);f.vertex(0);check(!f.seal(m));
    f.start();for(unsigned i=0;i<3;++i)f.vertex(i);f.sender.write(f.address(2));check(!f.seal(m));
    f.start();f.sender.store(16,f.mem.data());check(!f.seal(m));
    f.start();f.sender.clip(f.regs);f.sender.clip(f.regs);check(!f.seal(m));
    f.start(1.1f,0,0,0,false);for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    f.start(1.1f,0,0,0,true,0);for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    f.start();f.regs.vf[19].w[0]=0x7f800000;for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    // The GIF register list is supplied by the caller, not fixed by the
    // authenticated microcode. A marked XYZ cannot borrow unobserved vertices.
    for(auto regs:{0x555ull,0x542ull,0x502ull,0x152ull,0x51512ull,0x412ull}) {
        f.start();put(f.mem,8,regs);for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    }
    for(unsigned prim:{0u,1u,2u,5u,6u,7u}) {
        f.start();auto tag=dword(f.mem.data());tag=(tag&~(7ull<<47))|(std::uint64_t(prim)<<47);put(f.mem,0,tag);
        for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    }
    f.start();put(f.mem,0,dword(f.mem.data())&~(1ull<<46));for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    f.start();f.vertex(1);f.vertex(0);f.vertex(2);check(!f.seal(m));
    f.start();f.vertex(0);f.vertex(2);f.vertex(3);check(!f.seal(m));
    for(unsigned address:{0u,4u,5u,12u,13u}) {
        f.start(1.1f,0,0,2);put(f.mem,0,1ull|(1ull<<60));put(f.mem,8,0xEull);put(f.mem,24,address);
        for(unsigned i=0;i<3;++i)f.vertex(i);
        check(f.sender.seal(f.mem.data(),0,12,m)==(address==0));
    }
    f.start();put(f.mem,0,(dword(f.mem.data())&~(7ull<<47))|(3ull<<47));for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));
    for(float scale:{1.f/160,1.f/640,1.f/1024,1.f/2048}) {
        f.start();f.regs.vf[8].w[0]=bits(scale);for(unsigned i=0;i<3;++i)f.vertex(i);check(!f.seal(m));
    }
    f.start(2.2f);f.regs.vf[7].w[3]=bits(2);f.regs.vf[8].w[0]=bits(1.f/160);
    for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));
    for(unsigned component:{0u,4u})for(auto value:{65536u,0xffffffffu,0x80000000u})for(unsigned vertex=0;vertex<3;++vertex) {
        f.start();
        for(unsigned i=0;i<3;++i) {
            f.sender.clip(f.regs);f.regs.clip=source_clip(f.regs);const auto at=f.address(i);f.sender.write(at);
            put(f.mem,at,100u+i);put(f.mem,at+4,200u+i);put(f.mem,at+8,300u+i);put(f.mem,at+12,32767u+unsigned((f.regs.clip&0x3ffff)!=0));
            if(i==vertex)put(f.mem,at+component,value);
            f.sender.store(at,f.mem.data());
        }
        check(!f.seal(m));
    }
    f.start();for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));const auto serial=m.serial,epoch=m.epoch;
    f.sender.reset();f.start();for(unsigned i=0;i<3;++i)f.vertex(i);check(f.seal(m));check(m.serial>serial&&m.epoch>epoch);
    const auto good=m;
    m.allow_native[0]=1;check(!valid_message(m));m=good;
    m.allow_native[1]=1;check(!valid_message(m));m=good;
    m.allow_native[10]=1;check(!valid_message(m));m=good;
    m.allow_native[9]=2;check(!valid_message(m));m=good;
    m.stream[9*16+13]&=0x7f;check(!valid_message(m));m=good;
    m.stream[1]&=0x7f;check(!valid_message(m));m=good;
    m.qwc=9;check(!valid_message(m));m=good;
    m.qwc=1025;check(!valid_message(m));m=good;
    m.reserved=1;check(!valid_message(m));m=good;
    m.serial=0;check(!valid_message(m));m=good;
    m.epoch=0;check(!valid_message(m));m=good;
    m.stream[9]=0x06;check(!valid_message(m));
    if(argc==2){
        std::ifstream in(argv[1],std::ios::binary);std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(in)),{});
        check(b.size()==9974324);auto code=std::span<const std::uint8_t>(b).subspan(0x2e2000,kProgramBytes);check(known_code(code));
        b[0x2e2000+0x480]^=1;check(!known_code(code));check(!known_code(code.first(kProgramBytes-1)));
    }
    std::cout<<"native VU visibility: "<<checks<<" checks passed\n";
}
