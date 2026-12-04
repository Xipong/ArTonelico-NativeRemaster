// Production io.cpp/state.hpp; disc stubs must never be reached by ROM reads.
#include "iop/io.hpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"
#include <iostream>
#include <stdexcept>
namespace ps2::disc {
bool is_native_data() { throw std::runtime_error("unexpected disc access"); }
bool read(std::uint32_t, std::uint32_t, void *) { throw std::runtime_error("unexpected disc access"); }
void read_native_file(const Entry &, std::uint64_t, void *, std::size_t) { throw std::runtime_error("unexpected disc access"); }
Entry restore_file(Entry saved) {
    if (saved.sector != 0) throw std::runtime_error("disc component unavailable");
    return saved;
}
}
namespace io = ps2::iop::io;
using ps2::state::Writer;
unsigned checks = 0;
void check(bool ok) { ++checks; if (!ok) throw std::runtime_error("state check failed"); }
void load(const std::vector<std::uint8_t> &v) { ps2::state::Reader r(v.data(), v.size()); io::state(r); }
std::vector<std::uint8_t> save() { Writer w; io::state(w); return w.out; }
void entry(Writer &w, int fd=3, std::uint32_t size=3, std::uint64_t pos=1,
           std::vector<std::uint8_t> memory={'a','b','c'}, std::uint8_t rom=1, std::uint32_t sector=0) {
    w.pod(fd); w.pod(sector); w.pod(size); w.pod(pos); w.vec(memory); w.pod(rom);
}
Writer header(std::uint32_t n=1) { Writer w; w.tag("iopio"); w.pod(n); return w; }
void rejected(const std::vector<std::uint8_t> &v) {
    const auto before=save(); bool threw=false;
    try { load(v); } catch (const std::runtime_error &) { threw=true; }
    check(threw); check(save()==before); check(io::seek(3,0,1)==1);
}
int main() {
    try {
        // Independently encode the pre-fix ABI, including a disc fd at EOF.
        auto good=header(2); entry(good); entry(good,63,100,100,{},0);
        load(good.out); check(save()==good.out);
        std::uint8_t out[8]={}; check(io::read(3,out,8)==2); check(out[0]=='b'&&out[1]=='c');
        check(io::read(3,out,8)==0); check(io::read(63,out,8)==0); load(good.out);
        for (std::size_t n=0;n<good.out.size();++n) {
            rejected({good.out.begin(),good.out.begin()+n});
        }
        for(int fd: {-1,0,2,64,999}) { auto w=header(); entry(w,fd); rejected(w.out); }
        { auto w=header(2); entry(w); entry(w); rejected(w.out); }
        { auto w=header(62); rejected(w.out); }
        { auto w=header(2); entry(w,3,2,0,{'x','y'}); entry(w,4,100,0,{},0,99); rejected(w.out); }
        { auto w=header(); entry(w,3,4); rejected(w.out); } // OOB ROM read before fix
        { auto w=header(); entry(w,3,2); rejected(w.out); }
        { auto w=header(); entry(w,3,3,4); rejected(w.out); }
        { auto w=header(); entry(w,3,3,1,{'a','b','c'},0); rejected(w.out); }
        for(std::uint8_t flag: {2,255}) { auto w=header(); entry(w,3,3,1,{'a','b','c'},flag); rejected(w.out); }
        { auto w=header(); entry(w,3,65537,0,std::vector<std::uint8_t>(65537),1); rejected(w.out); }
        { auto w=header(); entry(w,3,0,0,{},1); load(w.out); check(save()==w.out); check(io::read(3,out,8)==0); }
        { auto w=header(); entry(w,3,0xffffffff,0xffffffff,{},0); load(w.out); check(save()==w.out); }
        { auto w=header(61); for(int fd=3;fd<64;++fd) entry(w,fd); load(w.out); check(save()==w.out); }
        auto empty=header(0); load(empty.out); check(save()==empty.out); check(io::seek(3,0,1)==-9);
        std::cout << checks << " checks passed\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
