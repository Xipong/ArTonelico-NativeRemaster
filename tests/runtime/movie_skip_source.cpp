// Test scaffolding only. The original instruction body is extracted privately.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>
union Reg { std::uint64_t d[2]; std::int64_t sd[2]; std::uint32_t w[4]; Reg():d{}{} };
struct Cpu { Reg r[32]; int budget=1000; std::uint32_t pc=0; };
static std::vector<std::uint8_t> ram(32*1024*1024);
static unsigned writes=0;
template<class T> T read(std::uint32_t p) { assert(p+sizeof(T)<=ram.size()); T value;std::memcpy(&value,ram.data()+p,sizeof(T));return value; }
template<class T> void write(std::uint32_t p,T value) { assert(p+sizeof(T)<=ram.size());std::memcpy(ram.data()+p,&value,sizeof(T));++writes; }
static auto ld32(std::uint32_t p){return read<std::uint32_t>(p);}
static auto ld64(std::uint32_t p){return read<std::uint64_t>(p);}
static auto ld8(std::uint32_t p){return read<std::uint8_t>(p);}
static void set32(Reg& r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
static void original_gate(Cpu& c) {
/* ORIGINAL_GATE */
}
int main(){
    constexpr std::uint32_t object=0x100000, stack=0x200000,gp=0x300000,edge=0xadea30;
    unsigned cases=0;
    for(auto elapsed:std::array<std::uint32_t,7>{0,1,29,30,31,32,0xffffffffu})
    for(auto button:std::array<std::uint32_t,8>{0,1,8,9,0x2000,0x4000,0xffff,0xfffffff7u})
    for(auto blocked:std::array<std::uint8_t,4>{0,1,127,255})
    for(auto sentinel:std::array<std::uint32_t,4>{0,1,2,0xffffffffu}) {
        Cpu c;c.r[16].d[0]=object;c.r[29].d[0]=stack;c.r[28].d[0]=gp;c.r[2].d[0]=sentinel;
        write(object+200,elapsed);write(edge,button);write(gp-28676,blocked);
        write<std::uint64_t>(stack,0xdeadbeef12345678ull);
        write<std::uint64_t>(stack+8,0x8765432112345678ull);
        write<std::uint64_t>(stack+16,0x14d034);
        const auto before=writes;
        original_gate(c);
        // ld32 sign-extends, so UINT32_MAX is unsigned-64 huge, not <31.
        const unsigned expected=(elapsed>=31 && (button&8) && blocked==0)?2:0;
        assert(c.r[2].d[0]==expected);
        assert(c.r[16].d[0]==0xdeadbeef12345678ull);
        assert(c.r[17].d[0]==0x8765432112345678ull);
        assert(c.r[29].w[0]==stack+32 && c.pc==0x14d034);
        assert(writes==before);
        assert(ld32(object+200)==elapsed && ld32(edge)==button && ld8(gp-28676)==blocked);
        ++cases;
    }
    assert(cases==896);std::cout<<cases<<" original movie skip cases\n";
}
