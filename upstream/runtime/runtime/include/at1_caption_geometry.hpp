#pragma once
#include <array>
#include <cstdint>
#include <cstdio>

namespace at1::caption_geometry {
enum class Source : unsigned { menu, battle_name, battle_command, battle_heading, battle_stat };
enum class Result : unsigned { packet_mismatch, layout_refused, prepared };
struct Record {
    Source source{}; Result result{};
    std::uint32_t widget{}, sprite{};
    int index{}, canvas_width{}, canvas_height{};
    // GS coordinates in 1/16 source pixels, before framebuffer/destination scale.
    std::int64_t expected_x0{}, expected_y0{}, expected_x1{}, expected_y1{};
    std::int64_t actual_x0{}, actual_y0{}, actual_x1{}, actual_y1{};
    std::int64_t canvas_x{}, canvas_y{};
};
// EE-thread-owned, bounded metadata only. Capture each source/outcome once:
// animated positions must not flood logs or retain game resource contents.
struct Trace {
    static constexpr unsigned capacity = 128;
    struct Key {
        Source source{}; Result result{}; std::uint32_t widget{}, sprite{};
        bool operator==(const Key &) const = default;
    };
    std::array<Key,capacity> seen{};
    unsigned count{};
    bool write(std::FILE *file, const Record &r) {
        if (!file || count == capacity) return false;
        const Key key{r.source,r.result,r.widget,r.sprite};
        for (unsigned i=0;i<count;++i) if (seen[i]==key) return false;
        seen[count++]=key;
        const char *source=r.source==Source::battle_name ? "battle-name" :
            r.source==Source::battle_command ? "battle-command" : r.source==Source::battle_heading ? "battle-heading" :
            r.source==Source::battle_stat ? "battle-stat" : "menu";
        const char *result=r.result==Result::packet_mismatch?"packet-mismatch":r.result==Result::layout_refused?"layout-refused":"prepared";
        const double ew=double(r.expected_x1)-double(r.expected_x0),eh=double(r.expected_y1)-double(r.expected_y0);
        // Zero means undefined ratio for a degenerate source, not a transform.
        const double sx=ew?(double(r.actual_x1)-double(r.actual_x0))/ew:0;
        const double sy=eh?(double(r.actual_y1)-double(r.actual_y0))/eh:0;
        std::fprintf(file,"[at1-caption-geometry] source=%s result=%s widget=%08x sprite=%08x index=%d "
            "expected16=%lld,%lld,%lld,%lld actual16=%lld,%lld,%lld,%lld "
            "canvas16=%lld,%lld canvas_size=%d,%d scale=%.6f,%.6f\n",
            source,result,unsigned(r.widget),unsigned(r.sprite),r.index,
            static_cast<long long>(r.expected_x0),static_cast<long long>(r.expected_y0),
            static_cast<long long>(r.expected_x1),static_cast<long long>(r.expected_y1),
            static_cast<long long>(r.actual_x0),static_cast<long long>(r.actual_y0),
            static_cast<long long>(r.actual_x1),static_cast<long long>(r.actual_y1),
            static_cast<long long>(r.canvas_x),static_cast<long long>(r.canvas_y),
            r.canvas_width,r.canvas_height,sx,sy);
        return true;
    }
};
}
