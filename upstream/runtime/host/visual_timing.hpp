#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace host_presentation {

// Render-owner evidence only. No IO in the frame loop, no retained pictures,
// and no source admission. Overflow stays explicit instead of dropping a hitch.
struct VisualSample {
    std::uint64_t output{},source{},epoch{},content{},submission{};
    std::int64_t game_ns{},begin_ns{},submitted_ns{},returned_ns{};
    bool success{};
    std::int64_t thread_cpu_ns{-1},native_record_cpu_ns{-1};
    std::int64_t shown_source_epoch{-1}, source_ready_ns{-1};

    void shown_source(bool retired, std::uint32_t visible_epoch, std::uint64_t ready_frame,
                      std::uint64_t ready_epoch, std::int64_t ready_ns) {
        if (!success || retired || !source) return;
        shown_source_epoch = visible_epoch;
        if (ready_frame == source && ready_epoch == visible_epoch && ready_ns > 0)
            source_ready_ns = ready_ns;
    }
};
template<std::size_t Capacity>
class VisualJournal {
    std::array<VisualSample,Capacity> samples_{};
    std::size_t count_{};
    bool overflow_{},closed_{};
public:
    void push(const VisualSample &sample) noexcept {
        if(closed_)return;
        if(count_==Capacity) {overflow_=true;return;}
        samples_[count_++]=sample;
    }
    void finish(std::FILE *stream) {
        if(closed_)return;
        closed_=true;
        std::fputs("[visual-timing] begin version=4\n",stream);
        for(std::size_t i=0;i<count_;++i) {
            const auto &s=samples_[i];
            std::fprintf(stream,"[visual-sample] output=%llu source=%llu epoch=%llu game_ns=%lld content=%llu submit=%llu begin_ns=%lld submitted_ns=%lld returned_ns=%lld success=%u thread_cpu_ns=%lld native_record_cpu_ns=%lld shown_source_epoch=%lld source_ready_ns=%lld\n",
                static_cast<unsigned long long>(s.output),static_cast<unsigned long long>(s.source),
                static_cast<unsigned long long>(s.epoch),static_cast<long long>(s.game_ns),
                static_cast<unsigned long long>(s.content),static_cast<unsigned long long>(s.submission),
                static_cast<long long>(s.begin_ns),static_cast<long long>(s.submitted_ns),
                static_cast<long long>(s.returned_ns),unsigned(s.success),static_cast<long long>(s.thread_cpu_ns),
                static_cast<long long>(s.native_record_cpu_ns), static_cast<long long>(s.shown_source_epoch),
                static_cast<long long>(s.source_ready_ns));
        }
        std::fprintf(stream,"[visual-timing] end records=%zu overflow=%u\n",count_,unsigned(overflow_));
    }
};
inline auto *visual_journal() {
    static const auto journal=[] {
        const auto *v=std::getenv("AT1_VISUAL_TIMING");
        return v && std::string_view(v)=="1" ? std::make_unique<VisualJournal<65536>>() : nullptr;
    }();
    return journal.get();
}
inline void finish_visual_journal() {
    if(auto *journal=visual_journal())journal->finish(stderr);
}
} // namespace host_presentation
