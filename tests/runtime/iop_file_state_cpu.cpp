// Production io.cpp/state.hpp; ROM reads never touch an installed source.
#include "iop/io.hpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"
#include <iostream>
#include <stdexcept>
namespace ps2::disc {
std::optional<Entry> find(const std::string &name) {
    if (name == "cdrom0:track") return Entry{10, 100, false, 3, 1};
    return {};
}
NativeFile open_native_file(const std::string &name) {
    const auto entry = find(name);
    if (!entry) return {};
    return {entry->mount, entry->size, [](auto, auto *, auto) { throw std::runtime_error("unexpected disc access"); }};
}
void read_native_file(const NativeFile &file, std::uint64_t offset, void *out, std::size_t size) {
    file.read(offset, out, size);
}
}
namespace io = ps2::iop::io;
using ps2::state::Writer;
unsigned checks = 0;
void check(bool ok) { ++checks; if (!ok) throw std::runtime_error("state check failed"); }
void load(const std::vector<std::uint8_t> &v) { ps2::state::Reader r(v.data(), v.size()); io::state(r); r.require_end(); }
std::vector<std::uint8_t> save() { Writer w; io::state(w); return w.out; }
void entry(Writer &w, int fd=3, std::string path="rom0:ROMVER", std::uint32_t size=15, std::uint64_t pos=1) {
    w.pod(fd); w.str(path); w.pod(size); w.pod(pos);
}
Writer header(std::uint32_t n=1, unsigned devices=0) {
    Writer w; w.tag("files"); w.count(devices);
    for (unsigned i=0;i<devices;++i) {
        std::string name="device"+std::to_string(i);
        w.str(name); w.pod(i);
    }
    w.pod(n); return w;
}
void rejected(const std::vector<std::uint8_t> &v) {
    const auto before=save(); bool threw=false;
    try { load(v); } catch (const std::runtime_error &) { threw=true; }
    check(threw); check(save()==before); check(io::seek(3,0,1)==1);
}
int main() {
    try {
        auto good=header(2,16); entry(good); entry(good,63,"cdrom0:track",100,100);
        load(good.out); check(save()==good.out);
        std::uint8_t out[8]={}; check(io::read(3,out,8)==8);
        check(std::memcmp(out,"220JC200",8)==0);
        check(io::read(63,out,8)==0); load(good.out);
        for (std::size_t n=0;n<good.out.size();++n) rejected({good.out.begin(),good.out.begin()+n});
        for(int fd: {-1,0,2,64,999}) { auto w=header(); entry(w,fd); rejected(w.out); }
        { auto w=header(2); entry(w); entry(w); rejected(w.out); }
        { auto w=header(0,17); rejected(w.out); }
        { auto w=header(62); rejected(w.out); }
        { auto w=header(2); entry(w); entry(w,4,"cdrom0:missing",100,0); rejected(w.out); }
        { auto w=header(); entry(w,3,"cdrom0:track",99,0); rejected(w.out); }
        { auto w=header(); entry(w,3,"rom0:ROMVER",15,16); rejected(w.out); }
        { auto w=header(); entry(w,3,std::string(4097, 'x')); rejected(w.out); }
        { auto w=header(61); for(int fd=3;fd<64;++fd) entry(w,fd); load(w.out); check(save()==w.out); }
        auto empty=header(0); load(empty.out); check(save()==empty.out); check(io::seek(3,0,1)==-9);
        std::cout << checks << " checks passed\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
