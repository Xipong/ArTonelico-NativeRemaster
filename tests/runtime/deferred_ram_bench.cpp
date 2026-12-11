// Build the same translation unit twice, pointing -I at each revision's
// upstream/runtime/runtime/include and native. Run one case per process.
// Nanoseconds cover guest loads/stores or one publication plus its consumer.
#include "ps2/memory.hpp"
#include "at1_backdrop_layout.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"

namespace {
using namespace ps2;
namespace b=at1::backdrop;
constexpr unsigned base=0x1000000, first=base+b::current_offset, last=base+b::old_offset;
constexpr unsigned iterations=2'000'000;

struct Pixels final : DeviceRamBytes {
    mutable unsigned reads{};
    std::uint8_t value=0xa5;
    bool readable() const override {return true;}
    void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
        if(offset+out.size()>extent)std::abort();
        ++reads;
        std::fill(out.begin(),out.end(),value);
    }
};
template<bool Alternate=false>
[[gnu::noinline]] std::uint64_t traffic(unsigned origin,unsigned mask,unsigned n,unsigned alternate=0) {
    std::uint64_t sum=0;
    unsigned seed=0x1010;
    for(unsigned i=0;i<n;++i) {
        seed=1664525u*seed+1013904223u;
        const auto at=(Alternate && (i&1) ? alternate:origin)+((seed>>8)&mask);
        sum+=ld32(at)+std::uint64_t(ld64(at+8));
        Reg128 quad;
        ld128(at+16,quad);
        sum^=quad.d[0]^quad.d[1];
        st32(at+8,seed+unsigned(sum));
    }
    return sum;
}
double nanoseconds() {
    // The workload runs on one thread. Repeat until each measurement spans
    // many ticks of the host implementation of std::clock().
    return 1e9*double(std::clock())/CLOCKS_PER_SEC;
}
}

int main(int argc,char **argv) {
    if(argc!=2) {
        std::fprintf(stderr,"usage: %s empty|outside|between|same-page|callback|"
            "callback-gap|two-gaps|two-callback-gaps|tile-republish|dual-republish|tile-overwrite|tile-hit|bank-hit\n",argv[0]);
        return 1;
    }
    const std::string_view mode=argv[1];
    const auto pixels=std::make_shared<Pixels>();
    if(mode=="tile-republish" || mode=="dual-republish") {
        // A still-pending old capture bank survives replacement of the
        // current tile. Neither publication should read either bank.
        const bool dual=mode=="dual-republish";
        if(dual)publish_device_ram(last,b::rgb_bytes,pixels);
        auto other=std::make_shared<Pixels>();
        other->value=0x5a;
        constexpr unsigned runs=131072;
        const auto before=nanoseconds();
        for(unsigned i=0;i<runs;++i)
            publish_device_ram(first,b::tile_bytes,(i&1)?other:pixels);
        const auto elapsed=nanoseconds()-before;
        // The materialization is outside the publication timer, but verifies
        // that the final publication owns the range and no old source was read.
        if(pixels->reads || other->reads || ld32(first)!=0x5a5a5a5au ||
           other->reads!=1 || deferred_ram::pending.load()!=dual)return 2;
        if(dual && (ld32(last)!=0xa5a5a5a5u || pixels->reads!=1 || deferred_ram::pending.load()))return 3;
        std::printf("%s %.3f ns/publication reads=%u\n",argv[1],elapsed/runs,other->reads+pixels->reads);
        return 0;
    }
    if(mode=="tile-overwrite" || mode=="tile-hit" || mode=="bank-hit") {
        const auto size=mode=="bank-hit" ? b::rgb_bytes : b::tile_bytes;
        const unsigned runs=mode=="bank-hit" ? 8192 : 131072;
        const auto before=nanoseconds();
        for(unsigned i=0;i<runs;++i) {
            publish_device_ram(first,size,pixels);
            if(mode=="tile-overwrite")ram_overwrite(first,size);
            else (void)ld32(first+(i%(size/4))*4);
        }
        const auto elapsed=nanoseconds()-before;
        const auto expected=mode=="tile-overwrite" ? 0u : runs;
        if(pixels->reads!=expected || deferred_ram::pending.load())return 2;
        std::printf("%s %.3f ns/publication reads=%u\n",argv[1],elapsed/runs,pixels->reads);
        return 0;
    }
    unsigned origin=base,mask=0xffc0,alternate=0;
    if(mode=="same-page") {
        publish_device_ram(first+512,128,pixels);
        origin=(first&~4095u)+1024;
        mask=0xc0;
    } else if(mode=="callback-gap" || mode=="two-gaps" || mode=="two-callback-gaps") {
        // Separate small pending writes with independently CPU-owned spans.
        // Alternation prevents a single last-gap cache from flattering the test.
        const unsigned count=mode=="callback-gap" ? 2:4;
        for(unsigned k=0;k<count;++k) {
            const auto at=first+k*0x30000;
            if(mode=="two-gaps")publish_device_ram(at,128,pixels);
            else defer_ram_write(at,128,[](auto *){std::abort();});
        }
        origin=first+4096;
        if(count==4)alternate=origin+0x30000;
    } else if(mode=="callback") {
        defer_ram_write(first,b::rgb_bytes,[](auto *) {std::abort();});
    } else if(mode=="outside" || mode=="between") {
        publish_device_ram(first,b::rgb_bytes,pixels);
        if(mode=="between") {
            publish_device_ram(last,b::rgb_bytes,pixels);
            origin=(first+b::rgb_bytes+255)&~255u;
        }
    } else if(mode!="empty")return 1;
    for(unsigned i=0;i<65536;++i)g_ram[origin+i]=std::uint8_t(i*17u+13u);
    if(alternate)for(unsigned i=0;i<65536;++i)g_ram[alternate+i]=std::uint8_t(i*17u+13u);
    if(alternate)traffic<true>(origin,mask,10000,alternate);
    else traffic(origin,mask,10000);
    const auto before=nanoseconds();
    const auto sum=alternate ? traffic<true>(origin,mask,iterations,alternate):traffic(origin,mask,iterations);
    const auto elapsed=nanoseconds()-before;
    if(pixels->reads)return 3;
    std::printf("%s %.4f ns/access digest=%016llx\n",argv[1],elapsed/(4*iterations),
        static_cast<unsigned long long>(sum));
}
