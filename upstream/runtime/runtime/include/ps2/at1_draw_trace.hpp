#pragma once

#include "at1/hal.h"
#include "at1/wgpu_draw_calls.hpp"
#include "ps2/at1_tail_trace.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <unordered_map>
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
          previous_counter_(std::exchange(::at1::wgpu_draw_calls::current,frame ? &frame->direct_calls : nullptr)) {}
    Current(const Current &)=delete;
    ~Current() {
        current=previous_;
        ::at1::wgpu_draw_calls::current=previous_counter_;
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

inline void direct_draw() {
    ::at1::wgpu_draw_calls::record();
}

inline void indirect_call(unsigned candidates,unsigned max_draws,bool count_command) {
    if (current) [[unlikely]] {
        ++current->indirect_calls;
        current->indirect_backend_calls+=count_command ? 1u : max_draws;
        current->indirect_candidates+=candidates;
    }
}

struct Readback {
    struct BucketRange {
        unsigned count, candidates;
        std::uint64_t count_offset, roster_offset;
    };
    std::shared_ptr<Frame> frame;
    std::vector<BucketRange> ranges;
    unsigned flush{};
    bool detail{};
    std::uint64_t bytes{};
    At1HalBuffer buffer{};
    ~Readback() { if (buffer) at1HalBufferRelease(buffer); }
};

struct EncoderWork {
    std::vector<std::shared_ptr<Frame>> frames;
    std::vector<std::unique_ptr<Readback>> readbacks;

    void watch(Frame &frame) {
        if (std::ranges::none_of(frames,[&](const auto &known) { return known.get()==&frame; }))
            frames.push_back(frame.shared_from_this());
    }

    void discard() {
        for (const auto &frame:frames) frame->discarded=true;
    }
};

class Pending {
    std::mutex mutex_;
    std::unordered_map<At1HalEncoder,EncoderWork> encoders_;
    std::unordered_map<At1HalCommandBuffer,EncoderWork> commands_;

    static void readback_complete(At1HalQueueWorkDoneStatus status, At1HalStringView, void *data) {
        std::unique_ptr<Readback> item(static_cast<Readback *>(data));
        auto &frame=*item->frame;
        if (status!=At1HalQueueWorkDoneStatus_Success || !at1HalBufferInvalidate(item->buffer,0,item->bytes)) {
            frame.incomplete=true;
            return;
        }
        const auto *values=static_cast<const std::uint32_t *>(at1HalBufferHostPointer(item->buffer));
        if (values) {
            const auto &id=frame.id();
            for (unsigned block=0;block<item->ranges.size();++block) {
                const auto range=item->ranges[block];
                const auto *roster=values+4*range.count;
                for (unsigned bucket=0;bucket<range.count;++bucket,values+=4) {
                    const auto draws=values[0], visible=values[1], first=values[2];
                    if (draws>visible || first>range.candidates || visible>range.candidates-first) {
                        frame.incomplete=true;
                        continue;
                    }
                    frame.indirect_draws+=draws;
                    frame.indirect_visible+=visible;
                    if (item->detail) {
                        std::array<char,2048> candidates{};
                        auto *end=candidates.data();
                        for (unsigned i=0;i<visible;++i) {
                            const auto last=candidates.data()+candidates.size()-1;
                            if (i && end!=last) *end++=',';
                            const auto value=roster[first+i];
                            if (value<first || value>=range.candidates) frame.incomplete=true;
                            const auto written=std::to_chars(end,last,value);
                            if (written.ec!=std::errc{}) {
                                frame.incomplete=true;
                                break;
                            }
                            end=written.ptr;
                        }
                        *end='\0';
                        std::fprintf(stderr,
                            "[draw-indirect-bucket] route=%s source=%llu next=%llu serial=%llu flush=%u block=%u "
                            "bucket=%u visible=%u draws=%u first_candidate=%u visible_candidates=%s\n",
                            id.route,number(id.source),number(id.next),number(id.serial),item->flush,block,bucket,
                            visible,draws,first,visible ? candidates.data() : "-");
                    }
                }
                if (item->detail) values+=range.candidates;
            }
        } else frame.incomplete=true;
    }
public:
    void watch(At1HalEncoder encoder) {
        const std::lock_guard lock(mutex_);
        encoders_[encoder].watch(*current);
    }

    void capture(At1HalDevice device,At1HalEncoder encoder,At1HalBuffer output,
                 std::span<const Readback::BucketRange> ranges,unsigned flush) {
        auto item=std::make_unique<Readback>();
        item->frame=current->shared_from_this();
        item->flush=flush;
        item->detail=bucket_details();
        item->ranges.assign(ranges.begin(),ranges.end());
        for (const auto range:ranges) item->bytes+=16ull*range.count+(item->detail ? 4ull*range.candidates : 0);
        auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.size=item->bytes;
        desc.usage=At1HalBufferUsage_CopyDst;desc.memory=At1HalMemory_Readback;
        item->buffer=at1HalDeviceCreateBuffer(device,&desc);
        if (!item->buffer) {
            current->incomplete=true;
            return;
        }
        std::uint64_t offset=0;
        for (const auto range:ranges) {
            const auto bytes=16ull*range.count;
            at1HalEncoderCopyBufferToBuffer(encoder,output,range.count_offset,item->buffer,offset,bytes);
            offset+=bytes;
            if (item->detail) {
                const auto roster_bytes=4ull*range.candidates;
                at1HalEncoderCopyBufferToBuffer(encoder,output,range.roster_offset,item->buffer,offset,roster_bytes);
                offset+=roster_bytes;
            }
        }
        const std::lock_guard lock(mutex_);
        auto &work=encoders_[encoder];
        work.watch(*item->frame);
        work.readbacks.push_back(std::move(item));
    }

    void finished(At1HalEncoder encoder,At1HalCommandBuffer commands) {
        const std::lock_guard lock(mutex_);
        auto item=encoders_.extract(encoder);
        if (item.empty()) return;
        if (!commands) {
            item.mapped().discard();
            return;
        }
        commands_.emplace(commands,std::move(item.mapped()));
    }

    void submit(At1HalDevice device,At1HalSubmissionIndex submission,std::span<const At1HalCommandBuffer> commands) {
        for (const auto command:commands) {
            EncoderWork item;
            {
                const std::lock_guard lock(mutex_);
                auto found=commands_.extract(command);
                if (found.empty()) continue;
                item=std::move(found.mapped());
            }
            for (const auto &frame:item.frames) ++frame->submissions;
            for (auto &readback:item.readbacks) {
                auto *data=readback.release();
                auto cb=AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
                cb.callback=readback_complete;
                cb.userdata1=data;
                at1HalOnSubmissionComplete(device,submission,cb);
            }
        }
    }

    void discard(At1HalEncoder encoder) {
        const std::lock_guard lock(mutex_);
        auto item=encoders_.extract(encoder);
        if (!item.empty()) item.mapped().discard();
    }

    void discard(At1HalCommandBuffer command) {
        const std::lock_guard lock(mutex_);
        auto item=commands_.extract(command);
        if (!item.empty()) item.mapped().discard();
    }
};

inline Pending &pending() { static Pending value; return value; }

inline void watch(At1HalEncoder encoder) {
    if (current) [[unlikely]] pending().watch(encoder);
}
inline At1HalCommandBuffer finish(At1HalEncoder encoder) {
    const auto commands=at1HalEncoderFinish(encoder,nullptr);
    if (tail_trace::range().first) [[unlikely]] pending().finished(encoder,commands);
    return commands;
}
inline void release(At1HalEncoder encoder) {
    if (tail_trace::range().first) [[unlikely]] pending().discard(encoder);
    at1HalEncoderRelease(encoder);
}
inline void release(At1HalCommandBuffer command) {
    if (tail_trace::range().first) [[unlikely]] pending().discard(command);
    at1HalCommandBufferRelease(command);
}

} // namespace ps2::draw_trace
