#include "at1_atlas_dma.hpp"
#include "gs/queue.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

// Wrap only the actual Ring's C heap calls. The metadata vector and other
// fixture allocations still use their ordinary allocators.
namespace spill_probe {
std::size_t size{},calls{},frees{};
bool fail{};
void *owned{};
}
extern "C" void *__real_malloc(std::size_t);
extern "C" void __real_free(void *);
extern "C" void *__wrap_malloc(std::size_t bytes) {
    if(bytes && bytes==spill_probe::size) {
        ++spill_probe::calls;
        if(spill_probe::fail){spill_probe::fail=false;return nullptr;}
        assert(!spill_probe::owned);
        spill_probe::owned=__real_malloc(bytes);return spill_probe::owned;
    }
    return __real_malloc(bytes);
}
extern "C" void __wrap_free(void *p) {
    if(p && p==spill_probe::owned){++spill_probe::frees;spill_probe::owned=nullptr;}
    __real_free(p);
}

int main() {
    namespace atlas=ps2::atlas_dma;
    using namespace ps2::gs::queue;
    Ring ring;ring.start(1024);
    Header h{};const std::uint8_t *payload{};
    unsigned delivered=0;
    for(unsigned count:{1u,17u,257u})for(unsigned iteration=0;iteration<31;++iteration) {
        std::vector<atlas::SideQuad> sides(count);
        for(unsigned i=0;i<count;++i){sides[i].strip[0].x16=i+1;sides[i].context=i&1;sides[i].tex0=0x1234+i;}
        atlas::WireBuffer wire;
        assert(!atlas::side_only::encode(atlas::epoch.load(),sides,wire).empty());
        const auto expected=wire;
        std::array<std::uint8_t,32> original;original.fill(iteration);
        spill_probe::size=wire.size();spill_probe::calls=spill_probe::frees=0;
        ring.hold();
        ring.post(kGif,3,2,original.data(),original.size());
        assert(ring.post_optional(kQmapSides,0,0,wire.data(),wire.size()));
        ring.post(kGif,3,2,original.data(),original.size());
        std::fill(wire.begin(),wire.end(),0xff);original.fill(0xff);sides.clear();
        assert(!ring.peek(h,payload));
        ring.flush();
        assert(ring.peek(h,payload) && h.type==kGif && h.arg1==2 && h.bytes==32);
        for(unsigned i=0;i<32;++i)assert(payload[i]==iteration);
        ring.pop(h);
        assert(ring.peek(h,payload) && h.type==kQmapSides && !h.arg0 && !h.arg1 && h.bytes==expected.size());
        assert(!std::memcmp(payload,expected.data(),expected.size()));
        unsigned cursor=0;
        assert(atlas::side_only::consume({payload,h.bytes},[&](std::span<const atlas::SideQuad> batch){
            assert(!batch.empty() && batch.size()<=atlas::side_batch_size);
            for(const auto &q:batch){assert(q.strip[0].x16==cursor+1 && q.tex0==0x1234+cursor);++cursor;}
        }));
        assert(cursor==count);delivered+=cursor;
        const auto spilled=sizeof(Header)+((expected.size()+15)&~std::size_t(15))>256;
        assert(spill_probe::calls==unsigned(spilled));
        assert(bool(spill_probe::owned)==spilled && !spill_probe::frees);
        ring.pop(h);
        assert(!spill_probe::owned && spill_probe::frees==unsigned(spilled));
        assert(ring.peek(h,payload) && h.type==kGif && h.arg1==2 && h.bytes==32);
        for(unsigned i=0;i<32;++i)assert(payload[i]==iteration);
        ring.pop(h);assert(ring.empty() && !ring.peek(h,payload));
    }
    // A real spill allocation failure leaves preceding held originals intact,
    // publishes nothing for the refused item and permits the next normal item.
    std::array<std::uint8_t,4096> large{};
    std::array<std::uint8_t,16> original{};
    spill_probe::size=large.size();spill_probe::calls=spill_probe::frees=0;spill_probe::fail=true;
    ring.hold();ring.post(kGif,3,1,original.data(),original.size());
    assert(!ring.post_optional(kQmapSides,0,0,large.data(),large.size()));
    assert(spill_probe::calls==1 && !spill_probe::fail && !spill_probe::owned);
    ring.post(kGif,3,1,original.data(),original.size());
    assert(!ring.peek(h,payload));ring.flush();
    for(unsigned i=0;i<2;++i){assert(ring.peek(h,payload) && h.type==kGif && h.bytes==16);ring.pop(h);}
    assert(ring.empty() && !ring.peek(h,payload) && !spill_probe::frees);
    spill_probe::size=0;
    assert(!ring.post_optional(kWrap,0,0,nullptr,0));
    assert(!ring.post_optional(static_cast<Type>(kQmapSides|Ring::kSpilled),0,0,original.data(),16));
    assert(!ring.post_optional(kQmapSides,0,0,nullptr,16));
    Ring stopped;assert(!stopped.post_optional(kQmapSides,0,0,original.data(),16));
    assert(ring.empty());

    // Test the real publication boundary, not a hand-written queue surrogate.
    // Present/foreign work revokes a pending empty bank; waits and already
    // queued VU/render processing leave it alone. Neither changes wire epoch.
    const std::array barriers{kGif,kGifNative,kGifScene,kGifAtlas,kVif1,kVif1Write,kNativeUi,
        kAuthoredScene,kAuthoredBand,kModelOwnership,kNativeModel,kPresent,kReset,kSoftReset,kGifReset,kVuReset,kState};
    const std::array benign{kQmapSides,kPath3Idle,kVuFence,kVblank};
    const auto stage=[&]{atlas::sides::discard();atlas::SideQuad q{};atlas::sides::stage(0x1000000,atlas::sides::scratch_base,q);assert(atlas::sides::pending.empty_frontier);};
    const auto consume=[&]{assert(ring.peek(h,payload));ring.pop(h);assert(ring.empty());};
    for(const auto owner:{Role::Emulation,Role::Vu,Role::Render}) {
        role()=owner;
        for(const auto type:barriers) {
            stage();const auto epoch=atlas::epoch.load();
            ring.post(type,0,0,original.data(),original.size());
            assert(atlas::sides::pending.empty_frontier==(owner!=Role::Emulation));
            atlas::SideQuad q{};atlas::sides::stage(0x1000000,atlas::sides::scratch_base,q);
            assert(atlas::sides::pending.empty_frontier==(owner!=Role::Emulation));
            assert(atlas::epoch.load()==epoch && atlas::sides::pending.count==2);consume();
        }
        for(const auto type:benign){stage();ring.post(type,0,0,original.data(),original.size());assert(atlas::sides::pending.empty_frontier);consume();}
    }
    role()=Role::Emulation;
    stage();assert(ring.try_post(kNativeModel,0,0,original.data(),original.size()));
    assert(!atlas::sides::pending.empty_frontier);consume();atlas::sides::discard();

    // Optional means allocation may refuse; ordinary backpressure must still
    // wait and preserve order instead of silently dropping a full-ring item.
    Ring full;full.start(1024);
    for(unsigned i=0;i<32;++i)full.post(kGif,3,i,original.data(),original.size());
    stage();assert(!full.try_post(kNativeModel,0,0,original.data(),original.size()));
    assert(atlas::sides::pending.empty_frontier);atlas::sides::discard();
    assert(!full.try_post(kQmapSides,0,0,original.data(),original.size()));
    std::atomic<bool> entered{},finished{};bool accepted=false;
    std::thread producer([&]{entered.store(true);accepted=full.post_optional(kQmapSides,0,0,original.data(),original.size());finished.store(true);});
    while(!entered.load())std::this_thread::yield();
    assert(!finished.load());
    for(unsigned i=0;i<32;++i){assert(full.peek(h,payload) && h.type==kGif && h.arg1==i);full.pop(h);}
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!finished.load() && std::chrono::steady_clock::now()<until)std::this_thread::yield();
    assert(finished.load());producer.join();assert(accepted);
    assert(full.peek(h,payload) && h.type==kQmapSides && !h.arg0 && !h.arg1 && h.bytes==16);
    full.pop(h);assert(full.empty());
    std::cout<<"PASS real Ring side-only ownership, wrap, spill, malloc refusal and ordered backpressure: "<<delivered<<" decoded quads\n";
}
