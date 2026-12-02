#pragma once
// Immutable parameter slices for native compute operations. Queue writes never
// overwrite an encoded slice, even when command buffers have not been submitted.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace ps2::renderer::gpu::hw {
struct NativeBufferSlice {
    At1HalBuffer buffer{};
    std::uint64_t offset{},size{};
    void bind(At1HalBindGroupEntry &entry) const {
        entry.buffer=buffer;entry.offset=offset;entry.size=size;
    }
};

template<std::size_t Words,At1HalBufferUsage Usage,bool Buffered=false,std::size_t Slots=128>
class NativeParameterArena {
    using Values=std::array<std::uint32_t,Words>;
    static_assert(Slots>0);
    static constexpr std::uint64_t slots_=Slots;
    At1HalBuffer page_{};
    std::uint64_t stride_{},next_{};
    Values last_{};
    bool last_written_{};
    const char *label_;
    // Only append-only CPU-owned parameters opt into buffering. GPU-written
    // slices (UV results, for example) retain their original immediate path.
    At1HalQueue queue_{};
    std::vector<std::byte> staging_;
    std::uint64_t dirty_begin_{},dirty_end_{};

public:
    explicit NativeParameterArena(const char *label="native parameter arena") : label_(label) {}
    NativeParameterArena(const NativeParameterArena &)=delete;
    NativeParameterArena &operator=(const NativeParameterArena &)=delete;
    ~NativeParameterArena() {reset();}
    void reset() {
        if(page_)at1HalBufferRelease(page_);
        page_=nullptr;next_=stride_=0;last_written_=false;
        queue_=nullptr;dirty_begin_=dirty_end_=0;staging_.clear();
    }

    // Publish the current immutable suffix before its encoder is handed off.
    // Existing slices are never written again, including when a previous
    // prefix is still finishing/submitting on the worker. The small amount of
    // alignment padding belongs to these new slots only.
    void flush() {
        if constexpr(Buffered) {
            if(dirty_begin_==dirty_end_)return;
            at1HalQueueWriteBuffer(queue_,page_,dirty_begin_,staging_.data()+dirty_begin_,dirty_end_-dirty_begin_);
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
                const auto alignment=std::uint64_t((Usage&At1HalBufferUsage_Uniform)!=0 ?
                    limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment);
                if(!alignment || alignment==AT1_HAL_LIMIT_U32_UNDEFINED)
                    throw std::runtime_error("Invalid native parameter buffer alignment");
                stride_=((sizeof(Values)+alignment-1)/alignment)*alignment;
                // An unusual adapter may have a smaller limit. In that case,
                // ordinary WGPU resource validation still rejects bad extents.
                if(stride_>limits.maxBufferSize/slots_)
                    throw std::runtime_error("Native parameter arena exceeds buffer limit");
            }
            auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
            desc.label={label_,std::strlen(label_)};
            desc.size=stride_*slots_;desc.usage=Usage|At1HalBufferUsage_CopyDst;
            if constexpr(Buffered) staging_.resize(desc.size);
            const auto page=at1HalDeviceCreateBuffer(device,&desc);
            if(!page)throw std::runtime_error("Cannot allocate native parameter arena");
            if(page_)at1HalBufferRelease(page_);
            page_=page;next_=0;
        }
        const auto offset=next_++*stride_;
        last_written_=false;
        return {page_,offset,sizeof(Values)};
    }

    NativeBufferSlice upload(At1HalDevice device,At1HalQueue queue,const Values &values) {
        if(last_written_ && next_ && values==last_)return {page_,(next_-1)*stride_,sizeof(values)};
        if constexpr(Buffered) {
            if(queue_ && queue_!=queue)flush();
            queue_=queue;
        }
        const auto slice=reserve(device);
        if constexpr(Buffered) {
            if(dirty_begin_==dirty_end_)dirty_begin_=slice.offset;
            std::memcpy(staging_.data()+slice.offset,values.data(),sizeof(values));
            dirty_end_=slice.offset+sizeof(values);
        } else at1HalQueueWriteBuffer(queue,slice.buffer,slice.offset,values.data(),sizeof(values));
        last_=values;last_written_=true;
        return slice;
    }
};
} // namespace ps2::renderer::gpu::hw
