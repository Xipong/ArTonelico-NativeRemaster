#include "at1_source_ram_view.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <vector>
static bool valid_range(std::span<const std::uint8_t> bytes, std::uint64_t address, unsigned size) {
    if (address == 0 || address > 32u * 1024u * 1024u) return false;
    const auto end = address + size;
    return end <= bytes.size() && end <= 32u * 1024u * 1024u;
}
static std::uint32_t old_u32(std::span<const std::uint8_t> r,std::uint32_t a){if(!valid_range(r,a,4))return 0xffffffffu;return r[a]|(std::uint32_t(r[a+1])<<8)|(std::uint32_t(r[a+2])<<16)|(std::uint32_t(r[a+3])<<24);}
static unsigned old_u16(std::span<const std::uint8_t> r,std::uint32_t a){return valid_range(r,a,2)?r[a]|(unsigned(r[a+1])<<8):0xffffu;}
int main(){
    constexpr unsigned cap=32u*1024u*1024u;std::vector<std::uint8_t> memory(cap+8);
    for(unsigned i=0;i<memory.size();++i)memory[i]=std::uint8_t(i*37u+11);
    unsigned checks=0;
    const std::array<std::uint64_t,14> addresses={0,1,2,3,7,63,64,cap-4,cap-1,cap,cap+1,UINT32_MAX,UINT64_MAX-2,UINT64_MAX};
    const std::array<unsigned,9> sizes={0,1,2,3,4,8,cap,UINT32_MAX-1,UINT32_MAX};
    for(unsigned length:{0u,1u,2u,3u,4u,7u,64u,cap-1,cap,cap+8}){
        std::span<const std::uint8_t> bytes(memory.data(),length);at1::source_ui::SourceRamView view(bytes);
        for(auto address:addresses)for(auto size:sizes){assert(view.range(address,size)==valid_range(bytes,address,size));++checks;}
        for(unsigned address:{0u,1u,2u,3u,4u,7u,63u,64u,cap-4,cap-3,cap-2,cap-1,cap,cap+1,UINT32_MAX}){assert(view.u16(address)==old_u16(bytes,address));assert(view.u32(address)==old_u32(bytes,address));checks+=2;}
        for(unsigned address=1;address<256;++address){assert(view.u16(address)==old_u16(bytes,address));assert(view.u32(address)==old_u32(bytes,address));checks+=2;}
    }
    // The view is read-only access, not a cached copy of mutable source storage.
    at1::source_ui::SourceRamView live(memory);
    assert(live.u16(7)==old_u16(memory,7));assert(live.u32(7)==old_u32(memory,7));
    memory[7]^=0xff;memory[10]^=0x55;
    assert(live.u16(7)==old_u16(memory,7));assert(live.u32(7)==old_u32(memory,7));checks+=4;
    std::cout<<"source RAM parity PASS: "<<checks<<" checks\n";
}
