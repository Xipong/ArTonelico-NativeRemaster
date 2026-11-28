#pragma once
// Immutable parameter slices for native compute operations. Queue writes never
// overwrite an encoded slice, even when command buffers have not been submitted.
#include <webgpu/webgpu.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace ps2::gs::gpu::hw {
struct NativeBufferSlice {
    WGPUBuffer buffer{};
    std::uint64_t offset{},size{};
    void bind(WGPUBindGroupEntry &entry) const {
        entry.buffer=buffer;entry.offset=offset;entry.size=size;
    }
};

template<std::size_t Words,WGPUBufferUsage Usage>
class NativeParameterArena {
    using Values=std::array<std::uint32_t,Words>;
    static constexpr std::uint64_t slots_=128;
    WGPUBuffer page_{};
    std::uint64_t stride_{},next_{};
    Values last_{};
    bool last_written_{};

public:
    NativeParameterArena()=default;
    NativeParameterArena(const NativeParameterArena &)=delete;
    NativeParameterArena &operator=(const NativeParameterArena &)=delete;
    ~NativeParameterArena() {reset();}
    void reset() {
        if(page_)wgpuBufferRelease(page_);
        page_=nullptr;next_=stride_=0;last_written_=false;
    }

    // The caller creates bindings before the next upload (or retains the buffer
    // handle itself). Encoders/bind groups own older pages when the arena rolls
    // over. No synchronous fence, frame-index assumption, or queue reuse needed.
    NativeBufferSlice reserve(WGPUDevice device) {
        if(!page_ || next_==slots_) {
            if(!stride_) {
                auto limits=WGPU_LIMITS_INIT;
                if(wgpuDeviceGetLimits(device,&limits)!=WGPUStatus_Success)
                    throw std::runtime_error("Cannot query native parameter buffer alignment");
                const auto alignment=std::uint64_t((Usage&WGPUBufferUsage_Uniform)!=0 ?
                    limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment);
                if(!alignment || alignment==WGPU_LIMIT_U32_UNDEFINED)
                    throw std::runtime_error("Invalid native parameter buffer alignment");
                stride_=((sizeof(Values)+alignment-1)/alignment)*alignment;
                // An unusual adapter may have a smaller limit. In that case,
                // ordinary WGPU resource validation still rejects bad extents.
                if(stride_>limits.maxBufferSize/slots_)
                    throw std::runtime_error("Native parameter arena exceeds buffer limit");
            }
            auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
            desc.label={"native parameter arena",22};
            desc.size=stride_*slots_;desc.usage=Usage|WGPUBufferUsage_CopyDst;
            const auto page=wgpuDeviceCreateBuffer(device,&desc);
            if(!page)throw std::runtime_error("Cannot allocate native parameter arena");
            if(page_)wgpuBufferRelease(page_);
            page_=page;next_=0;
        }
        const auto offset=next_++*stride_;
        last_written_=false;
        return {page_,offset,sizeof(Values)};
    }

    NativeBufferSlice upload(WGPUDevice device,WGPUQueue queue,const Values &values) {
        if(last_written_ && next_ && values==last_)return {page_,(next_-1)*stride_,sizeof(values)};
        const auto slice=reserve(device);
        wgpuQueueWriteBuffer(queue,slice.buffer,slice.offset,values.data(),sizeof(values));
        last_=values;last_written_=true;
        return slice;
    }
};
} // namespace ps2::gs::gpu::hw
