#include "../../vulkan_offscreen.hpp"
#include "native_parameter_arena.hpp"
#include <cassert>
#include <vector>

using namespace ps2::renderer::gpu::hw;
using Encoder = vulkan_test::Owned<At1VkEncoder,at1VkEncoderRelease>;
template<std::size_t Words> using Values = std::array<std::uint32_t,Words>;

template<std::size_t Words> Values<Words> value(unsigned index) {
    Values<Words> result;
    for (unsigned i=0;i<Words;++i) result[i]=0x80000000u^(index*0x10203u+i*17u);
    return result;
}

template<std::size_t Words,At1VkBufferUsage Usage=At1VkBufferUsage_Uniform>
void immutable_pages(const vulkan_test::Gpu &gpu,const At1VkLimits &limits) {
    constexpr unsigned count=4097;
    constexpr auto bytes=sizeof(Values<Words>);
    const auto device=gpu.device.get();
    NativeParameterArena<Words,Usage|At1VkBufferUsage_TransferSrc> arena;
    const auto receipt=gpu.buffer((count+1)*bytes,At1VkBufferUsage_TransferDst,nullptr,At1VkMemory_Readback);
    const auto alignment=Usage==At1VkBufferUsage_Uniform ? limits.minUniformBufferOffsetAlignment :
                                                          limits.minStorageBufferOffsetAlignment;
    Encoder commands(at1VkBeginEncoding(device));
    for (unsigned i=0;i<count;++i) {
        const auto slice=arena.upload(device,value<Words>(i));
        assert(slice.offset%alignment==0 && slice.offset%limits.nonCoherentAtomSize==0);
        assert(slice.size==bytes);
        at1VkEncoderCopyBufferToBuffer(commands.get(),slice.buffer,slice.offset,receipt.get(),i*bytes,bytes);
        // Submit earlier readers while the host appends and flushes later slots.
        if (i==36 || i==511 || i==1024) {
            arena.flush();
            gpu.submit(commands.get());
            commands.reset(at1VkBeginEncoding(device));
        }
    }
    const auto last=arena.upload(device,value<Words>(count-1));
    at1VkEncoderCopyBufferToBuffer(commands.get(),last.buffer,last.offset,receipt.get(),count*bytes,bytes);
    arena.flush();
    arena.reset();
    const auto fence=gpu.submit(commands.get());
    std::vector<Values<Words>> observed(count+1);
    gpu.read_buffer(receipt.get(),observed.size()*bytes,observed.data(),fence);
    for (unsigned i=0;i<count;++i) assert(observed[i]==value<Words>(i));
    assert(observed.back()==value<Words>(count-1));
}

void device_outputs(const vulkan_test::Gpu &gpu) {
    const auto device=gpu.device.get();
    NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_TransferSrc> literals;
    NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_TransferSrc|At1VkBufferUsage_TransferDst,
                         At1VkMemory_Device> outputs;
    const auto a=outputs.reserve(device), b=outputs.reserve(device);
    const auto first=literals.upload(device,value<4>(7)), second=literals.upload(device,value<4>(19));
    literals.flush();
    const auto receipt=gpu.buffer(2*a.size,At1VkBufferUsage_TransferDst,nullptr,At1VkMemory_Readback);
    Encoder commands(at1VkBeginEncoding(device));
    at1VkEncoderCopyBufferToBuffer(commands.get(),first.buffer,first.offset,a.buffer,a.offset,a.size);
    at1VkEncoderCopyBufferToBuffer(commands.get(),second.buffer,second.offset,b.buffer,b.offset,b.size);
    outputs.flush();
    at1VkEncoderCopyBufferToBuffer(commands.get(),a.buffer,a.offset,receipt.get(),0,a.size);
    at1VkEncoderCopyBufferToBuffer(commands.get(),b.buffer,b.offset,receipt.get(),a.size,b.size);
    outputs.reset();
    literals.reset();
    std::array<Values<4>,2> observed;
    gpu.read_buffer(receipt.get(),sizeof(observed),observed.data(),gpu.submit(commands.get()));
    assert(observed[0]==value<4>(7) && observed[1]==value<4>(19));
}

int main() {
    vulkan_test::Gpu gpu("vulkan-cpu");
    auto limits=At1VkLimits{};
    assert(at1VkDeviceGetLimits(gpu.device.get(),&limits)==At1VkStatus_Success);
    immutable_pages<52>(gpu,limits);
    immutable_pages<88>(gpu,limits);
    immutable_pages<160>(gpu,limits);
    immutable_pages<4>(gpu,limits);
    immutable_pages<136,At1VkBufferUsage_Storage>(gpu,limits);
    device_outputs(gpu);
}
