#include "gs/queue.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>

int main() {
    using namespace ps2::gs::queue;
    Ring ring;
    ring.start(1024);
    std::array<std::uint8_t,176> gif;
    std::array<std::uint8_t,40> claim;
    Header h;
    const std::uint8_t *p;
    std::array<std::uint8_t,16> wire_header;
    for (unsigned i=0;i<31;++i) { // repeatedly cross the wrap marker
        gif.fill(i);
        claim.fill(100+i);
        wire_header.fill(50+i);
        ring.hold();
        if(i&1) ring.post_with_trailer(kGifNative,3,11,gif.data(),gif.size(),wire_header.data(),wire_header.size(),
                                       claim.data(),claim.size());
        else ring.post_with_trailer(kGif,3,11,gif.data(),gif.size(),claim.data(),claim.size());
        gif.fill(0xff);
        wire_header.fill(0xff);
        claim.fill(0xff);
        assert(!ring.peek(h,p));
        ring.flush();
        const unsigned header_size=i&1 ? wire_header.size() : 0;
        assert(ring.peek(h,p) && h.type==(header_size ? kGifNative : kGif) &&
               h.arg0==3 && h.arg1==11 && h.bytes==216+header_size);
        for (unsigned j=0;j<176;++j) assert(p[j]==i);
        for (unsigned j=176;j<176+header_size;++j) assert(p[j]==50+i);
        for (unsigned j=176+header_size;j<216+header_size;++j) assert(p[j]==100+i);
        ring.pop(h);
        assert(ring.empty() && !ring.peek(h,p));
    }
    // Optional metadata must not trigger a heap spill when the original fits.
    std::array<std::uint8_t,240> full{};
    full.back()=123;
    ring.post_with_trailer(kGifNative,3,15,full.data(),full.size(),wire_header.data(),wire_header.size(),
                           claim.data(),claim.size());
    assert(ring.peek(h,p) && h.type==kGifNative && h.arg1==15 && h.bytes==full.size());
    assert(std::memcmp(p,full.data(),full.size())==0);
    ring.pop(h);
    assert(ring.empty());
    // Same fallback when the original has to spill; still exactly one item.
    std::array<std::uint8_t,256> spilled{};
    spilled.back()=124;
    ring.post_with_trailer(kGif,3,16,spilled.data(),spilled.size(),claim.data(),claim.size());
    assert(ring.peek(h,p) && h.type==kGif && h.arg1==16 && h.bytes==spilled.size());
    assert(std::memcmp(p,spilled.data(),spilled.size())==0);
    ring.pop(h);
    assert(ring.empty() && !ring.peek(h,p));
}
