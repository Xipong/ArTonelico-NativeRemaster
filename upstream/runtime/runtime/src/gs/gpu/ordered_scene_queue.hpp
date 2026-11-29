#pragma once

#include <webgpu/webgpu.h>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace ps2::gs::gpu::ordered_scene_queue {

// Finishing an encoder has no queue effect. While a prefix finishes on a
// worker, the owner may record more commands, but an immediate mutation of
// shared queue state must first publish the prefix. Fresh, never encoded
// allocations and append-only parameter slices need no such barrier.
class PrefixBoundary {
    WGPUQueue queue_;
    void *context_;
    void (*publish_)(void *);
    static inline thread_local const PrefixBoundary *active_{};

public:
    PrefixBoundary(WGPUQueue queue, void *context, void (*publish)(void *))
        : queue_(queue), context_(context), publish_(publish) {
        assert(!active_);
        active_=this;
    }
    ~PrefixBoundary() { active_=nullptr; }
    PrefixBoundary(const PrefixBoundary &)=delete;
    PrefixBoundary &operator=(const PrefixBoundary &)=delete;

    static void before_mutation(WGPUQueue queue) {
        if (const auto *scope=active_;scope && queue==scope->queue_)
            scope->publish_(scope->context_);
    }
};

inline void write_buffer(WGPUQueue queue,WGPUBuffer buffer,std::uint64_t offset,
                         const void *data,std::size_t size) {
    PrefixBoundary::before_mutation(queue);
    wgpuQueueWriteBuffer(queue,buffer,offset,data,size);
}

} // namespace ps2::gs::gpu::ordered_scene_queue
