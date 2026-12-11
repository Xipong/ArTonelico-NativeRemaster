#include "at1_room_visibility.hpp"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <latch>
#include <new>
#include <thread>

namespace {
thread_local std::size_t fail_allocation_size{};
}
void *operator new(std::size_t size) {
    if(size==fail_allocation_size && size) {
        fail_allocation_size=0;
        throw std::bad_alloc();
    }
    if(auto *p=std::malloc(size ? size : 1))return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept {std::free(p);}
void operator delete(void *p,std::size_t) noexcept {std::free(p);}

using namespace ps2::scene_source;
constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
constexpr Basis basis{identity[0],identity[1],identity[2]};

static Camera camera(float x=0) {
    Camera result;
    result.identity=result.generation=result.sample=1;
    result.view=result.projection=identity;
    result.projection[0][0]=result.projection[1][1]=result.projection[3][3]=1024;
    result.view[3][0]=x;
    return result;
}
static RoomAperture aperture(const Camera &view,RoomViewport viewport={640,448,1.f},
                             std::array<unsigned,2> origin={0,0}) {
    const auto value=RoomAperture::make(view,basis,viewport,origin);
    assert(value);
    return *value;
}
static std::vector<RoomPlacement> placements(std::size_t count) {
    const auto point=std::make_shared<WorldGeometry>();point->count=1;
    std::vector<RoomPlacement> result;
    for(unsigned i=0;i<count;++i)
        result.push_back({{0,0,point},{float(i%64)*32,float(i/64)*32,0,1}});
    return result;
}
static void check_members(const RoomVisibility &room,const RoomAperture &view,
                          const RoomVisibility::Mask &mask) {
    assert(mask.size()==room.size());
    for(std::size_t i=0;i<room.size();++i) {
        const auto &member=room.placement(i);
        const auto leaf=RoomBounds::placement(*member.mesh.geometry,member.anchor);
        assert(bool(mask[i])==(view.classify(leaf)!=RoomAperture::Coverage::outside));
    }
}

int main() {
    // Publication metadata and cadence do not alter the numeric aperture.
    RoomVisibility room(placements(4097));
    auto view=camera(-256);
    const auto first=room.sample(aperture(view));
    for(unsigned i=0;i<8192;++i) {
        view.sample=i+2;view.generation=i+1;view.time={1,i};
        view.eye[0]=float(i);view.axes[0][0]=float(i);
        assert(room.sample(aperture(view))==first);
    }
    auto work=room.sample_work();
    assert(work.requests==8193 && work.reused==8192 && work.materialized==1);
    check_members(room,aperture(view),*first);

    // Source and interpolated cameras alternate without discarding either
    // proof. An evicted mask remains valid for an older recorded picture.
    const auto second_view=aperture(camera(-680));
    const auto second=room.sample(second_view);
    for(unsigned i=0;i<1024;++i) {
        assert(room.sample(aperture(view))==first);
        assert(room.sample(second_view)==second);
    }
    assert(room.sample_work().materialized==2);
    const auto first_bytes=*first;
    auto changed=camera(-1024);
    for(float scale:{1.f,.75f,.625f})for(unsigned width:{320u,640u,1024u})
        for(unsigned height:{224u,448u})for(unsigned origin:{0u,3200u}) {
            const auto next=aperture(changed,{width,height,scale},{origin,origin});
            const auto sample=room.sample(next);
            check_members(room,next,*sample);
        }
    assert(*first==first_bytes);
    assert(room.sample(aperture(view))!=first); // the old lease did not keep its cache slot
    auto perspective=camera();perspective.projection[2][3]=1;
    assert(!RoomAperture::make(perspective,basis,{640,448,1.f},{0,0}));

    // A failed new aperture cannot evict either completed result or poison
    // retry. Fault exactly the byte mask allocation, after its control block.
    const auto before_second=room.sample(second_view);
    const auto before=room.sample_work();
    fail_allocation_size=room.size();
    try {room.sample(aperture(camera(-512)));assert(false);}
    catch(const std::bad_alloc &) {}
    assert(!fail_allocation_size);
    assert(room.sample_work().materialized==before.materialized);
    assert(room.sample(second_view)==before_second);
    const auto retried=room.sample(aperture(camera(-512)));
    check_members(room,aperture(camera(-512)),*retried);

    // Retirement is independent of the mask lease, including an empty room.
    std::shared_ptr<const RoomVisibility::Mask> retired;
    {
        RoomVisibility other(placements(65));
        retired=other.sample(aperture(camera()));
        check_members(other,aperture(camera()),*retired);
        assert(retired->size()==65 && retired!=first);
    }
    assert(retired->size()==65 && (*retired)[1]);
    assert(RoomVisibility({}).sample(aperture(camera()))->empty());

    // Concurrent first admission builds each of two immutable proofs once.
    RoomVisibility shared(placements(1025));
    const auto a=aperture(camera()),b=aperture(camera(-512));
    std::latch start(4);
    std::array<std::thread,4> threads;
    for(unsigned lane=0;lane<threads.size();++lane)threads[lane]=std::thread([&,lane] {
        start.arrive_and_wait();
        for(unsigned i=0;i<1024;++i) {
            const auto &which=(i+lane)%2 ? a : b;
            const auto sampled=shared.sample(which);
            check_members(shared,which,*sampled);
        }
    });
    for(auto &thread:threads)thread.join();
    const auto concurrent=shared.sample_work();
    assert(concurrent.requests==4096 && concurrent.reused==4094 && concurrent.materialized==2);
    std::cout << "room visibility: 8193 observations, 8192 retained, one traversal; "
                 "aperture changes, eviction, allocation retry and concurrent readers PASS\n";
}
