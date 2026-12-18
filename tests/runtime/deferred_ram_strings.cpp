#include "../fixtures/ram_probe.hpp"
#include "ps2/memory.hpp"

#include <cassert>
#include <thread>
#include <vector>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
}

int main() {
    using namespace ps2;
    constexpr unsigned at=0x2000;
    std::memcpy(g_ram+at,"ABCD",5);
    std::vector<unsigned> completions;
    const auto put=[&](unsigned offset,std::string_view text,unsigned id) {
        publish_ram_probe(at+offset,text.size(),[&,text,id](std::uint8_t *out) {
            std::memcpy(out,text.data(),text.size());
            completions.push_back(id);
        });
    };
    // Address order differs from publication order. The second writer removes the
    // backing NUL. The next NUL appears inside an overlapping later write.
    put(32,"z",1);
    put(4,"efghijkl",2);
    put(8,std::string_view("X\0Y",3),3);
    put(10,"later",4);
    assert(ram_uncontended_span(at,40).size()==4);
    assert(ram_c_string(at,4).data()==nullptr && completions.empty());
    bool refused=false;
    std::thread foreign([&] {
        try {(void)ram_c_string(at+128,8);}
        catch(const std::logic_error &) {refused=true;}
    });
    foreign.join();
    assert(refused && completions.empty());
    assert(ram_c_string(at,40)=="ABCDefghX");
    assert((completions==std::vector<unsigned>{2,3}));
    assert(ram_uncontended_span(at+8,20).size()==2);
    assert(ram_c_string(at+9,20).data()==reinterpret_cast<const char *>(g_ram+at+9));
    assert(completions.size()==2);
    ram_observe_all();
    assert((completions==std::vector<unsigned>{2,3,4,1}));

    // The last of two writes to the terminator is the observed value. A
    // write starting just behind the new terminator remains pending.
    put(1,std::string_view("\0",1),5);
    put(1,"bc",6);
    put(3,std::string_view("\0",1),7);
    put(4,"x",8);
    assert(ram_c_string(at,3).data()==nullptr && completions.back()==6);
    assert(ram_c_string(at,4)=="Abc" && completions.back()==7);
    ram_observe_all();
    assert((completions==std::vector<unsigned>{2,3,4,1,6,7,8}));

    // A wide speculative extent clamps to real RAM. A NUL at the very
    // last byte can itself be supplied by the deferred device.
    g_ram[kRamSize-2]='q';
    publish_ram_probe(kRamSize-1,1,[](std::uint8_t *out){*out=0;});
    assert(ram_uncontended_span(kRamSize-2,SIZE_MAX).size()==1);
    assert(ram_c_string(kRamSize-2,SIZE_MAX)=="q");
    assert(ram_uncontended_span(kRamSize,SIZE_MAX).empty());
    assert(ram_c_string(kRamSize,SIZE_MAX).data()==nullptr);
}
