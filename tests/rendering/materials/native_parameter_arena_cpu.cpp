// Exercise immutable mapped parameters at the native Vulkan resource boundary.
#include "native_parameter_arena.hpp"
#include <cassert>
#include <iostream>
#include <vector>

struct At1HalBufferImpl {
    std::vector<std::byte> host,visible;
    std::vector<bool> live_atoms;
    At1HalMemory memory;
    unsigned refs=1;
};
namespace {
unsigned flushes{},created{},destroyed{};
unsigned binding_alignment=256,atom_size=256;
At1HalDevice device=reinterpret_cast<At1HalDevice>(1);
}
extern "C" At1HalStatus at1HalDeviceGetLimits(At1HalDevice,At1HalLimits *limits) {
    limits->minUniformBufferOffsetAlignment=binding_alignment;
    limits->minStorageBufferOffsetAlignment=binding_alignment;
    limits->nonCoherentAtomSize=atom_size;
    limits->maxBufferSize=1u<<24;
    return At1HalStatus_Success;
}
extern "C" At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *desc) {
    ++created;
    return new At1HalBufferImpl{
        std::vector<std::byte>(desc->size,std::byte{0xcc}),
        std::vector<std::byte>(desc->size,std::byte{0xdd}),
        std::vector<bool>((desc->size+atom_size-1)/atom_size),desc->memory};
}
extern "C" void at1HalBufferAddRef(At1HalBuffer buffer) { ++buffer->refs; }
extern "C" void at1HalBufferRelease(At1HalBuffer buffer) {
    assert(buffer && buffer->refs);
    if(!--buffer->refs) { ++destroyed;delete buffer; }
}
extern "C" void *at1HalBufferHostPointer(At1HalBuffer buffer) {
    assert(buffer->memory==At1HalMemory_Upload);
    return buffer->host.data();
}
extern "C" At1HalBool at1HalBufferFlush(At1HalBuffer buffer,std::uint64_t offset,std::uint64_t bytes) {
    assert(buffer->memory==At1HalMemory_Upload && offset+bytes<=buffer->host.size());
    const auto first=offset/atom_size,last=(offset+bytes+atom_size-1)/atom_size;
    for(auto atom=first;atom<last;++atom)
        assert(!buffer->live_atoms[atom] && "host flush overlaps an earlier in-flight GPU reader");
    const auto begin=first*atom_size,end=std::min<std::uint64_t>(last*atom_size,buffer->host.size());
    std::memcpy(buffer->visible.data()+begin,buffer->host.data()+begin,end-begin);
    ++flushes;
    return true;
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
    assert(!std::memcmp(slice.buffer->visible.data()+slice.offset,expected.data(),sizeof expected));
}
void retain_gpu_reader(NativeBufferSlice slice) {
    const auto first=slice.offset/atom_size,last=(slice.offset+slice.size+atom_size-1)/atom_size;
    for(auto atom=first;atom<last;++atom)slice.buffer->live_atoms[atom]=true;
}

template<std::size_t Words,At1HalBufferUsage Usage=At1HalBufferUsage_Uniform> void immutable_pages() {
    NativeParameterArena<Words,Usage> arena;
    std::vector<NativeBufferSlice> retained;
    constexpr unsigned count=4097;
    for(unsigned i=0;i<count;++i) {
        const auto slice=arena.upload(device,value<Words>(i));
        assert(slice.offset%binding_alignment==0 && slice.offset%atom_size==0);
        at1HalBufferAddRef(slice.buffer);
        retained.push_back(slice);
        // Earlier source frames keep reading their slices while new values
        // are appended and later published on the same persistent page.
        if(i==36 || i==511 || i==1024) {
            arena.flush();
            for(unsigned j=0;j<=i;++j) {
                equal(retained[j],value<Words>(j));
                retain_gpu_reader(retained[j]);
            }
        }
    }
    arena.flush();
    const auto published=flushes;
    const auto last=arena.upload(device,value<Words>(count-1));
    assert(last.buffer==retained.back().buffer && last.offset==retained.back().offset);
    retain_gpu_reader(last);
    arena.flush();assert(flushes==published);
    // Arena retirement cannot revoke allocations retained by older frames.
    arena.reset();
    for(unsigned i=0;i<count;++i)equal(retained[i],value<Words>(i));
    for(auto slice:retained)at1HalBufferRelease(slice.buffer);
    std::cout<<Words*4<<"-byte parameters: "<<count
             <<" records; disjoint host/GPU atom ownership and retained bytes exact\n";
}

void cancelled_consumer() {
    NativeParameterArena<52,At1HalBufferUsage_Uniform> parameters;
    const auto initial=parameters.upload(device,value<52>(10));
    parameters.flush();equal(initial,value<52>(10));retain_gpu_reader(initial);
    // A cancelled optional recording may leave an immutable cached slice.
    // Reusing it for the next successful recording must publish its bytes.
    const auto refused=parameters.upload(device,value<52>(11));
    const auto reused=parameters.upload(device,value<52>(11));
    assert(refused.buffer==reused.buffer && refused.offset==reused.offset);
    parameters.flush();equal(initial,value<52>(10));equal(reused,value<52>(11));
    retain_gpu_reader(reused);
    const auto published=flushes;
    parameters.upload(device,value<52>(12));
    parameters.reset();assert(flushes==published);
}

void device_outputs() {
    NativeParameterArena<4,At1HalBufferUsage_Storage,At1HalMemory_Device> outputs;
    NativeParameterArena<4,At1HalBufferUsage_Storage> literals;
    const auto first=outputs.reserve(device),second=outputs.reserve(device);
    assert(first.buffer->memory==At1HalMemory_Device && second.buffer->memory==At1HalMemory_Device);
    std::fill_n(first.buffer->visible.data()+first.offset,first.size,std::byte{0x7b});
    std::fill_n(second.buffer->visible.data()+second.offset,second.size,std::byte{0xa4});
    const auto literal=literals.upload(device,value<4>(1));
    literals.flush();outputs.flush();
    equal(literal,value<4>(1));
    for(unsigned i=0;i<first.size;++i)assert(first.buffer->visible[first.offset+i]==std::byte{0x7b});
    for(unsigned i=0;i<second.size;++i)assert(second.buffer->visible[second.offset+i]==std::byte{0xa4});
    std::cout<<"GPU outputs remain device-owned while literal upload is published; bytes exact\n";
}

int main() {
    for(const auto alignments: {std::array{16u,256u},std::array{256u,64u},std::array{512u,512u}}) {
        binding_alignment=alignments[0];atom_size=alignments[1];
        immutable_pages<52>();
        immutable_pages<88>();
        immutable_pages<160>();
        immutable_pages<4>();
        immutable_pages<136,At1HalBufferUsage_Storage>();
        cancelled_consumer();device_outputs();
    }
    assert(created==destroyed);
}
