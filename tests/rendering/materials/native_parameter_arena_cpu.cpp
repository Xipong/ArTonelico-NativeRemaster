// Exercise immutable parameter ownership at the actual WebGPU API boundary.
#include "native_parameter_arena.hpp"
#include <cassert>
#include <iostream>
#include <vector>

struct At1HalBufferImpl {
    std::vector<std::byte> bytes;
    unsigned refs=1;
};
namespace {
unsigned writes{},created{},destroyed{};
unsigned alignment=256;
At1HalDevice device=reinterpret_cast<At1HalDevice>(1);
At1HalQueue queue=reinterpret_cast<At1HalQueue>(2);
}
extern "C" At1HalStatus at1HalDeviceGetLimits(At1HalDevice,At1HalLimits *limits) {
    limits->minUniformBufferOffsetAlignment=alignment;
    limits->minStorageBufferOffsetAlignment=alignment;
    limits->maxBufferSize=1u<<24;
    return At1HalStatus_Success;
}
extern "C" At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *desc) {
    assert((desc->usage&At1HalBufferUsage_CopyDst)!=0);
    ++created;
    return new At1HalBufferImpl{std::vector<std::byte>(desc->size,std::byte{0xcc})};
}
extern "C" void at1HalBufferAddRef(At1HalBuffer buffer) { ++buffer->refs; }
extern "C" void at1HalBufferRelease(At1HalBuffer buffer) {
    assert(buffer && buffer->refs);
    if(!--buffer->refs) { ++destroyed;delete buffer; }
}
extern "C" void at1HalQueueWriteBuffer(At1HalQueue q,At1HalBuffer buffer,std::uint64_t offset,
                                    const void *data,std::size_t bytes) {
    assert(q==queue && offset+bytes<=buffer->bytes.size());
    assert(offset%4==0 && bytes%4==0);
    std::memcpy(buffer->bytes.data()+offset,data,bytes);
    ++writes;
}

using namespace ps2::renderer::gpu::hw;
template<std::size_t Words> using Values=std::array<std::uint32_t,Words>;
template<std::size_t Words> Values<Words> value(unsigned index) {
    Values<Words> result;
    for(unsigned i=0;i<Words;++i)result[i]=0x80000000u^(index*0x10203u+i*17u);
    return result;
}
template<std::size_t Words> void equal(NativeBufferSlice slice,const Values<Words> &expected) {
    assert(slice.size==sizeof expected);
    assert(!std::memcmp(slice.buffer->bytes.data()+slice.offset,expected.data(),sizeof expected));
}

template<std::size_t Words,At1HalBufferUsage Usage=At1HalBufferUsage_Uniform> void immutable_pages() {
    NativeParameterArena<Words,Usage,true> arena;
    std::vector<NativeBufferSlice> retained;
    constexpr unsigned count=4097;
    const auto begin=writes;
    for(unsigned i=0;i<count;++i) {
        const auto slice=arena.upload(device,queue,value<Words>(i));
        assert(slice.offset%alignment==0);
        at1HalBufferAddRef(slice.buffer);
        retained.push_back(slice);
        // This stands in for a binding retained across a page rollover and
        // several later encoders. Before its ordered handoff, flush the tail.
        if(i==36 || i==511 || i==1024) {
            arena.flush();
            for(unsigned j=0;j<=i;++j)equal(retained[j],value<Words>(j));
        }
    }
    arena.flush();
    // Each full page is sent once; the deliberately split first page adds
    // one tail, and the page beginning at 1024 is split once more.
    assert(writes-begin==35);
    const auto flushed=writes;
    const auto last=arena.upload(device,queue,value<Words>(count-1));
    assert(last.buffer==retained.back().buffer && last.offset==retained.back().offset);
    arena.flush();assert(writes==flushed);
    // Arena retirement cannot revoke buffers already owned by older frames.
    arena.reset();
    for(unsigned i=0;i<count;++i)equal(retained[i],value<Words>(i));
    for(auto slice:retained)at1HalBufferRelease(slice.buffer);
    std::cout<<Words*4<<"-byte parameters: "<<count<<" records, "<<writes-begin
             <<" queue writes including three ordered handoffs; retained bytes exact\n";
}

template<std::size_t Words> void field_upload_equivalence() {
    NativeParameterArena<Words,At1HalBufferUsage_Storage> immediate;
    NativeParameterArena<Words,At1HalBufferUsage_Storage,true> buffered;
    std::vector<NativeBufferSlice> old_slices,new_slices;
    const auto begin=writes;
    constexpr unsigned count=257;
    for(unsigned i=0;i<count;++i) {
        auto old_slice=immediate.upload(device,queue,value<Words>(i));
        auto new_slice=buffered.upload(device,queue,value<Words>(i));
        at1HalBufferAddRef(old_slice.buffer);at1HalBufferAddRef(new_slice.buffer);
        old_slices.push_back(old_slice);new_slices.push_back(new_slice);
        if(i==36 || i==127 || i==count-1) {
            buffered.flush();
            // These are the byte ranges consumed by the recorded bindings;
            // older encoders may still hold slices across subsequent pages.
            for(unsigned j=0;j<=i;++j) {
                equal(old_slices[j],value<Words>(j));
                equal(new_slices[j],value<Words>(j));
            }
        }
    }
    const auto calls=writes-begin;
    assert(calls==count+4); // 257 immediate writes, four batched writes
    immediate.reset();buffered.reset();
    for(unsigned i=0;i<count;++i) {
        equal(new_slices[i],value<Words>(i));
        at1HalBufferRelease(old_slices[i].buffer);at1HalBufferRelease(new_slices[i].buffer);
    }
    std::cout<<Words*4<<"-byte field records: "<<count<<" individual writes versus "
             <<calls-count<<" batched writes; bytes exact at every handoff\n";
}

int main() {
    for(unsigned a:{64u,256u,512u}) {
        alignment=a;
        immutable_pages<52>();
        immutable_pages<88>();
        immutable_pages<160>();
        immutable_pages<4>(); // CPU-written UV operation uniforms
        // Ordinary and wide field metadata are storage bindings. Exercise the
        // same append/flush/rollover contract with their production widths.
        immutable_pages<136,At1HalBufferUsage_Storage>();
        immutable_pages<264,At1HalBufferUsage_Storage>();
        field_upload_equivalence<136>();
        field_upload_equivalence<264>();
    }
    {
        NativeParameterArena<52,At1HalBufferUsage_Uniform,true> staged;
        const auto before=writes;
        const auto initial=staged.upload(device,queue,value<52>(10));
        const auto pending=staged.upload(device,queue,value<52>(10));
        assert(initial.buffer==pending.buffer && initial.offset==pending.offset && writes==before);
        staged.flush();equal(initial,value<52>(10));assert(writes==before+1);
        // An optional recording can be refused after caching a new immutable
        // slice. Its later successful consumer may reuse that very slice:
        // flush must still publish it, even without another dirty upload.
        const auto refused=staged.upload(device,queue,value<52>(11));
        const auto reused=staged.upload(device,queue,value<52>(11));
        assert(refused.buffer==reused.buffer && refused.offset==reused.offset && writes==before+1);
        staged.flush();equal(initial,value<52>(10));equal(reused,value<52>(11));
        assert(writes==before+2);
        staged.upload(device,queue,value<52>(12));
        staged.reset();assert(writes==before+2); // abandoned device/scene has no submitted consumer
    }
    // Immediate/GPU-written arenas keep their contract and do not overwrite
    // a reserved output when a later CPU value is published.
    NativeParameterArena<4,At1HalBufferUsage_Storage> immediate;
    const auto before=writes;
    auto first=immediate.upload(device,queue,value<4>(1));
    at1HalBufferAddRef(first.buffer);
    auto output=immediate.reserve(device);
    std::fill_n(output.buffer->bytes.data()+output.offset,output.size,std::byte{0x7b});
    auto next=immediate.upload(device,queue,value<4>(2));
    assert(writes==before+2);
    immediate.flush();assert(writes==before+2);
    equal(first,value<4>(1));equal(next,value<4>(2));
    for(unsigned i=0;i<output.size;++i)assert(output.buffer->bytes[output.offset+i]==std::byte{0x7b});
    immediate.reset();at1HalBufferRelease(first.buffer);
    assert(created==destroyed);
}
