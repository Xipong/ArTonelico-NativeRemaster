#pragma once
// Immutable native parameter slices. Host-authored pages are persistently
// mapped; GPU-produced values use device memory and have no CPU upload path.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace ps2::renderer::gpu::hw {
struct NativeBufferSlice {
    At1HalBuffer buffer{};
    std::uint64_t offset{},size{};
    void bind(At1HalBindGroupEntry &entry) const {
        entry.buffer=buffer;entry.offset=offset;entry.size=size;
    }
};

template<std::size_t Words,At1HalBufferUsage Usage,
         At1HalMemory Memory=At1HalMemory_Upload,std::size_t Slots=128>
class NativeParameterArena {
    using Values=std::array<std::uint32_t,Words>;
    static_assert(Slots>0);
    static constexpr std::uint64_t slots_=Slots;
    At1HalBuffer page_{};
    std::uint64_t stride_{},next_{};
    Values last_{};
    bool last_written_{};
    const char *label_;
    std::byte *mapped_{};
    std::uint64_t dirty_begin_{},dirty_end_{};

public:
    explicit NativeParameterArena(const char *label="native parameter arena") : label_(label) {}
    NativeParameterArena(const NativeParameterArena &)=delete;
    NativeParameterArena &operator=(const NativeParameterArena &)=delete;
    ~NativeParameterArena() {reset();}
    void reset() {
        if(page_)at1HalBufferRelease(page_);
        page_=nullptr;next_=stride_=0;last_written_=false;
        mapped_=nullptr;dirty_begin_=dirty_end_=0;
    }

    // Publish only the new suffix. Atom-aligned slots never share host-write
    // ownership with an earlier slice that the GPU may still be reading.
    void flush() {
        if constexpr(Memory==At1HalMemory_Upload) {
            if(dirty_begin_==dirty_end_)return;
            if(!at1HalBufferFlush(page_,dirty_begin_,dirty_end_-dirty_begin_))
                throw std::runtime_error("Cannot publish native parameter suffix");
            dirty_begin_=dirty_end_=0;
        }
    }

    // The caller creates bindings before the next upload (or retains the buffer
    // handle itself). Encoders/bind groups own older pages when the arena rolls
    // over. No synchronous fence, frame-index assumption, or queue reuse needed.
    NativeBufferSlice reserve(At1HalDevice device) {
        if(!page_ || next_==slots_) {
            flush();
            if(!stride_) {
                auto limits=AT1_HAL_LIMITS_INIT;
                if(at1HalDeviceGetLimits(device,&limits)!=At1HalStatus_Success)
                    throw std::runtime_error("Cannot query native parameter buffer alignment");
                auto alignment=std::uint64_t((Usage&At1HalBufferUsage_Uniform)!=0 ?
                    limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment);
                if(!alignment || alignment==AT1_HAL_LIMIT_U32_UNDEFINED)
                    throw std::runtime_error("Invalid native parameter buffer alignment");
                if constexpr(Memory==At1HalMemory_Upload)
                    alignment=std::max(alignment,limits.nonCoherentAtomSize);
                stride_=((sizeof(Values)+alignment-1)/alignment)*alignment;
                if(stride_>limits.maxBufferSize/slots_)
                    throw std::runtime_error("Native parameter arena exceeds buffer limit");
            }
            auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
            desc.label={label_,std::strlen(label_)};
            desc.size=stride_*slots_;desc.usage=Usage;desc.memory=Memory;
            const auto page=at1HalDeviceCreateBuffer(device,&desc);
            if(!page)throw std::runtime_error("Cannot allocate native parameter arena");
            std::byte *mapped=nullptr;
            if constexpr(Memory==At1HalMemory_Upload) {
                mapped=static_cast<std::byte *>(at1HalBufferHostPointer(page));
                if(!mapped) {
                    at1HalBufferRelease(page);
                    throw std::runtime_error("Native parameter page is not host visible");
                }
            }
            if(page_)at1HalBufferRelease(page_);
            page_=page;mapped_=mapped;next_=0;
        }
        const auto offset=next_++*stride_;
        last_written_=false;
        return {page_,offset,sizeof(Values)};
    }

    NativeBufferSlice upload(At1HalDevice device,const Values &values) {
        static_assert(Memory==At1HalMemory_Upload);
        if(last_written_ && next_ && values==last_)return {page_,(next_-1)*stride_,sizeof(values)};
        const auto slice=reserve(device);
        if(dirty_begin_==dirty_end_)dirty_begin_=slice.offset;
        std::memcpy(mapped_+slice.offset,values.data(),sizeof(values));
        dirty_end_=slice.offset+sizeof(values);
        last_=values;last_written_=true;
        return slice;
    }
};
} // namespace ps2::renderer::gpu::hw
