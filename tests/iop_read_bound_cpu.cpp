// Exercise production bounded installed-file and ROM publication without game data.
#include "iop/io.hpp"
#include "iop/iop.hpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

namespace {
bool guarded=false;
std::size_t largest=0;
unsigned checks=0, dispatches=0;
void check(bool ok) { ++checks; if (!ok) throw std::runtime_error("read bound check failed"); }
}
void *operator new(std::size_t n) {
    if (guarded) { largest=std::max(largest,n); if(n>8192) throw std::bad_alloc(); }
    if(auto *p=std::malloc(n?n:1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p,std::size_t) noexcept { std::free(p); }
void operator delete[](void *p,std::size_t) noexcept { std::free(p); }
namespace ps2::iop {
std::uint8_t g_ram[kRamSize]={};
std::uint32_t g_watch_lo=0,g_watch_hi=0;
void write8(std::uint32_t a,std::uint8_t v) { ++dispatches; g_ram[phys(a)&(kRamSize-1)]=v; }
}
namespace ps2::disc {
Entry restore_file(Entry saved) { return saved; }
void read_native_file(const Entry &, std::uint64_t offset, void *out, std::size_t size) {
    auto *p = static_cast<std::uint8_t *>(out);
    for (std::size_t i = 0; i < size; ++i) p[i] = static_cast<std::uint8_t>(offset + i);
}
bool read_native_file(const Entry &file, std::uint64_t offset, std::size_t size, const ByteSink &sink) {
    std::vector<std::uint8_t> bytes(size);
    read_native_file(file, offset, bytes.data(), bytes.size());
    sink(0, bytes.data(), bytes.size());
    return true;
}
}
namespace ps2::iop::io { int read_to_iop(int fd, std::uint32_t dst, std::uint32_t size); }
namespace io=ps2::iop::io;
void restore(bool rom,std::uint32_t size,std::uint64_t position) {
    ps2::state::Writer w;w.tag("iopio");
    std::uint32_t count=1,sector=0;int fd=3;std::vector<std::uint8_t> memory;
    if(rom) { memory.resize(size);for(std::size_t i=0;i<size;++i)memory[i]=static_cast<std::uint8_t>(i); }
    w.pod(count);w.pod(fd);w.pod(sector);w.pod(size);w.pod(position);w.vec(memory);w.pod(rom);
    ps2::state::Reader r(w.out.data(),w.out.size());io::state(r);
}
int main() {
    try {
        for(bool rom:{false,true}) for(bool watch:{false,true})
        for(auto request:{17u,0x7fffffffu,0xffffffffu}) {
            restore(rom,14,3);
            std::fill_n(ps2::iop::g_ram,64,0xa5);
            ps2::iop::g_watch_hi=watch?1:0;dispatches=0;largest=0;guarded=true;
            const auto n=io::read_to_iop(3,8,request);guarded=false;
            check(n==11);check(largest<=11);check(io::seek(3,0,1)==14);
            check(dispatches==(watch?11u:0u));
            for(unsigned i=0;i<64;++i)check(ps2::iop::g_ram[i]==(i>=8&&i<19?i-5:0xa5));
            largest=0;guarded=true;check(io::read_to_iop(3,8,request)==0);guarded=false;check(largest==0);
        }
        restore(true,14,3);largest=0;guarded=true;
        check(io::read_to_iop(3,8,0)==0);check(io::read_to_iop(-1,8,0xffffffffu)==-9);
        guarded=false;check(largest==0);check(io::seek(3,0,1)==3);
        std::cout<<checks<<" checks passed\n";
    } catch(const std::exception &e) { guarded=false;std::cerr<<e.what()<<'\n';return 1; }
}
