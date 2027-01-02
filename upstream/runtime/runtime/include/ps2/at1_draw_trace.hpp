#pragma once

#include "at1/vulkan.h"
#include "at1/vulkan_draw_calls.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/indirect_readback.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace ps2::draw_trace {

struct FrameId {
    const char *route;
    std::uint64_t source, next, serial;
    std::int64_t sample_offset, sample_span;
};

inline bool bucket_details() {
    static const bool result=[] {
        const auto *value=std::getenv("AT1_WORLD_DRAW_SPLIT_TRACE");
        return value && std::string_view(value)=="1";
    }();
    return result;
}

inline auto number(std::uint64_t value) { return static_cast<unsigned long long>(value); }

struct Frame : std::enable_shared_from_this<Frame> {
    const FrameId key;
    std::uint64_t source_objects{}, visible_on_cpu{}, uncullable_candidates{};
    std::uint64_t direct_calls{}, indirect_calls{}, indirect_backend_calls{}, indirect_candidates{};
    std::uint64_t material_buckets{}, coverage_passes{};
    std::uint64_t world_batches{}, world_batch_draws{}, placement_rosters{}, placement_roster_draws{};
    std::uint64_t field_placement_runs{}, field_placement_run_draws{};
    unsigned indirect_flushes{};
    bool sealed{};
    std::atomic<bool> incomplete{}, discarded{};
    std::atomic<std::uint64_t> indirect_draws{}, indirect_visible{}, submissions{};

    explicit Frame(FrameId key_) : key(key_) {}
    const FrameId &id() const { return key; }

    void bucket(unsigned flush,unsigned block,unsigned bucket,unsigned visible,
                unsigned draws,unsigned first,const char *candidates) const {
        std::fprintf(stderr,
            "[draw-indirect-bucket] route=%s source=%llu next=%llu serial=%llu flush=%u block=%u "
            "bucket=%u visible=%u draws=%u first_candidate=%u visible_candidates=%s\n",
            key.route,number(key.source),number(key.next),number(key.serial),flush,block,bucket,
            visible,draws,first,candidates);
    }

    ~Frame() {
        if (!sealed || (key.next && (!submissions || discarded))) return;
        const auto visible=indirect_visible.load();
        const auto drawn=indirect_draws.load();
        const bool available=!incomplete && !discarded && drawn<=visible &&
            visible>=uncullable_candidates && visible<=indirect_candidates;
        std::fprintf(stderr,
            "[draw-frame] route=%s source=%llu next=%llu serial=%llu sample_offset=%lld sample_span=%lld submissions=%llu "
            "source_objects=%llu visible_objects=%lld direct_draw_calls=%llu indirect_api_calls=%llu "
            "indirect_backend_calls=%llu indirect_candidates=%llu indirect_draws=%lld material_buckets=%llu coverage_passes=%llu "
            "world_batches=%llu world_batch_draws=%llu placement_rosters=%llu placement_roster_draws=%llu "
            "field_placement_runs=%llu field_placement_run_draws=%llu\n",
            key.route,number(key.source),number(key.next),number(key.serial),
            static_cast<long long>(key.sample_offset),static_cast<long long>(key.sample_span),number(submissions),
            number(source_objects),available ? static_cast<long long>(visible_on_cpu+visible-uncullable_candidates) : -1ll,
            number(direct_calls),number(indirect_calls),number(indirect_backend_calls),number(indirect_candidates),
            available ? static_cast<long long>(drawn) : -1ll,number(material_buckets),number(coverage_passes),
            number(world_batches),number(world_batch_draws),number(placement_rosters),number(placement_roster_draws),
            number(field_placement_runs),number(field_placement_run_draws));
    }
};

inline thread_local Frame *current{};
inline thread_local std::shared_ptr<Frame> source_frame;

inline std::shared_ptr<Frame> open(const char *route,std::uint64_t source,std::uint64_t next=0,
                                  std::int64_t offset=0,std::int64_t span=0) {
    if (!tail_trace::includes(next ? next : source) && !(next && tail_trace::includes(source))) return {};
    static std::atomic<std::uint64_t> serial{};
    return std::make_shared<Frame>(FrameId{route,source,next,++serial,offset,span});
}

class Current {
    Frame *previous_;
    std::uint64_t *previous_counter_;
public:
    explicit Current(const std::shared_ptr<Frame> &frame)
        : previous_(std::exchange(current,frame.get())),
          previous_counter_(std::exchange(::at1::vulkan_draw_calls::current,frame ? &frame->direct_calls : nullptr)) {}
    Current(const Current &)=delete;
    ~Current() {
        current=previous_;
        ::at1::vulkan_draw_calls::current=previous_counter_;
    }
};

inline void begin_source(std::uint64_t id) {
    if (source_frame && source_frame->id().source==id) return;
    source_frame=open("source",id);
}

inline void seal_source(std::uint64_t id) {
    if (source_frame && source_frame->id().source==id) {
        source_frame->sealed=true;
        source_frame.reset();
    }
}

inline void indirect_call(unsigned candidates,unsigned max_draws,bool count_command) {
    if (current) [[unlikely]] {
        ++current->indirect_calls;
        current->indirect_backend_calls+=count_command ? 1u : max_draws;
        current->indirect_candidates+=candidates;
    }
}

using Pending=IndirectReadback<Frame>;

inline Pending &pending() { static Pending value; return value; }

inline void watch(At1VkEncoder encoder) {
    if (current) [[unlikely]] pending().watch(encoder,*current);
}
inline At1VkCommandBuffer finish(At1VkEncoder encoder) {
    const auto commands=at1VkEncoderFinish(encoder);
    if (tail_trace::range().first) [[unlikely]] pending().finished(encoder,commands);
    return commands;
}
inline void release(At1VkEncoder encoder) {
    if (tail_trace::range().first) [[unlikely]] pending().discard(encoder);
    at1VkEncoderRelease(encoder);
}
inline void release(At1VkCommandBuffer command) {
    if (tail_trace::range().first) [[unlikely]] pending().discard(command);
    at1VkCommandBufferRelease(command);
}

} // namespace ps2::draw_trace
