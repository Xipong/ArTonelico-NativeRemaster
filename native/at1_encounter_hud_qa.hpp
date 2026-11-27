#pragma once

// Opt-in bounded source-frame evidence. This observes existing GS writes; it
// does not select the native route or affect frame/presentation scheduling.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace at1::encounter_hud_qa {
struct Range {
    std::uint64_t first{},last{};
    bool contains(std::uint64_t frame) const noexcept {return first && first<=frame && frame<=last;}
    static Range parse(std::string_view value) noexcept {
        const auto split=value.find(':');
        if(split==value.npos)return {};
        const auto *end=value.data()+value.size();
        const auto *middle=value.data()+split;
        Range r;
        const auto a=std::from_chars(value.data(),middle,r.first);
        const auto b=std::from_chars(middle+1,end,r.last);
        if(a.ec!=std::errc{} || a.ptr!=middle || b.ec!=std::errc{} || b.ptr!=end ||
           !r.first || r.last<r.first || r.last-r.first>=120)return {};
        return r;
    }
};
inline bool armed(std::uint64_t frame) noexcept {
    static const auto range=[] {
        const auto *value=std::getenv("AT1_QA_ENCOUNTER_KICKS");
        const auto r=value ? Range::parse(value) : Range{};
        if(r.first)
            std::fprintf(stderr,"[native-hud-encounter] armed=%llu:%llu\n",
                         static_cast<unsigned long long>(r.first),static_cast<unsigned long long>(r.last));
        return r;
    }();
    return range.contains(frame);
}
// Called by the EE producer only. Cap total refusal output even if the same
// source is entered repeatedly, rewound, or never reaches the return seam.
inline void refused(std::uint64_t frame,unsigned owner,const char *stage,const char *reason,
                    unsigned observed=0,unsigned expected=0) noexcept {
    static unsigned remaining=240;
    if(!armed(frame) || !remaining)return;
    --remaining;
    std::fprintf(stderr,"[native-hud-encounter] frame=%llu owner=%08x stage=%s refusal=%s observed=%u expected=%u\n",
                 static_cast<unsigned long long>(frame),owner,stage,reason,observed,expected);
}
inline void admitted(std::uint64_t frame,std::uint64_t epoch,unsigned owner,unsigned count,unsigned marked) noexcept {
    std::fprintf(stderr,"[native-hud-encounter] frame=%llu epoch=%llu owner=%08x submitted=1 expected_kicks=%u marked=%u\n",
                 static_cast<unsigned long long>(frame),static_cast<unsigned long long>(epoch),owner,count,marked);
}
inline void retired(std::uint64_t frame,std::uint64_t epoch,unsigned owner,unsigned part,
                    std::uint64_t target) noexcept {
    if(!armed(frame))return;
    std::fprintf(stderr,"[native-hud-encounter] frame=%llu epoch=%llu owner=%08x part=%u retired_kicks=1 gs_frame=%llx\n",
                 static_cast<unsigned long long>(frame),static_cast<unsigned long long>(epoch),owner,part,
                 static_cast<unsigned long long>(target));
}
} // namespace at1::encounter_hud_qa
