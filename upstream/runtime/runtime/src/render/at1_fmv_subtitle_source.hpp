#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_asset_input.hpp"
#include "at1_resource_selection.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>

namespace ps2::renderer::at1_fmv {

class SubtitleSource {
    std::array<const subtitles::Movie *,104> admission_{};
    std::uint64_t mount_{};
    std::vector<subtitles::Movie> movies_;

    static std::vector<subtitles::Movie> load(std::string_view selected, std::uint64_t &delivered, double &read_ms) {
        namespace selection = ::at1::resource_selection;
        const auto input = selection::select_utf8(selected);
        selection::verify(input,selection::Shape::file);
        const auto start = std::chrono::steady_clock::now();
        ::at1::asset_input::File file(input.path);
        const auto size = file.extent();
        if (size < 44 || size > subtitles::max_pack_size)
            throw std::runtime_error("subtitle pack size outside format bounds");
        const auto bytes = std::make_unique_for_overwrite<std::uint8_t[]>(size);
        file.read_exact(bytes.get(),size,delivered);
        if (file.extent() != size) throw std::runtime_error("subtitle pack extent changed during read");
        read_ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        auto parsed = subtitles::parse({bytes.get(),static_cast<std::size_t>(size)});
        if (!parsed) throw std::runtime_error("subtitle pack format or ELF identity mismatch");
        return std::move(*parsed);
    }

public:
    SubtitleSource() = default;
    SubtitleSource(const SubtitleSource &) = delete;
    SubtitleSource &operator=(const SubtitleSource &) = delete;

    // Call after the real disc mount and before EE starts (or with EE and GS
    // quiescent after a remount). Published Frame pointers borrow this storage.
    void prepare(std::string_view selected) noexcept {
        admission_ = {};
        movies_.clear();
        mount_ = disc::mount_revision();
        if (selected.empty()) return;
        const auto start = std::chrono::steady_clock::now();
        unsigned matched = 0;
        std::uint64_t delivered = 0;
        double read_ms = 0;
        try {
            movies_ = load(selected,delivered,read_ms);
            for (const auto &movie : movies_) try {
                const auto *retail = retail_movie(movie.record);
                if (!retail || movie.width != retail->geometry.decoded_width() ||
                    movie.height != retail->geometry.decoded_height()) continue;
                const auto member = disc::find(std::string(retail->path));
                if (!member || member->directory || !member->component || !member->mount || member->size != movie.bytes)
                    continue;
                // Installed components are admitted by the mount. The importer
                // owns byte verification; subtitle binding only compares the
                // declared source identity, dimensions and size. No movie I/O.
                const auto declared = disc::component_declared_sha256(*member);
                if (declared && *declared == movie.sha) {
                    admission_[movie.record] = &movie;
                    ++matched;
                } else {
                    std::fprintf(stderr,"[native-fmv-subtitles] record=%u SFD catalog identity mismatch\n",movie.record);
                }
            } catch (const std::exception &error) {
                std::fprintf(stderr,"[native-fmv-subtitles] record=%u original: %s\n",movie.record,error.what());
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr,"[native-fmv-subtitles] original: %s\n",error.what());
        }
        std::fprintf(stderr,"[native-fmv-subtitles] prepared %u/%zu records, 0 bytes hashed, pack_bytes=%llu read_ms=%.2f total_ms=%.2f\n",
                     matched,movies_.size(),static_cast<unsigned long long>(delivered),read_ms,
                     std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }

    const subtitles::Movie *bound(unsigned record) const noexcept {
        // The immutable catalog and every admission expire together on close/remount.
        return record < admission_.size() && mount_ == disc::mount_revision() ? admission_[record] : nullptr;
    }


    const subtitles::Movie *find(unsigned record, unsigned picture, unsigned rate) const noexcept {
        if (picture == subtitles::no_picture) return nullptr;
        const auto *movie=bound(record);
        return movie && rate==movie->rate && picture<movie->frames ? movie : nullptr;
    }
};

inline SubtitleSource &subtitle_source() {
    static SubtitleSource source;
    return source;
}

} // namespace ps2::renderer::at1_fmv
