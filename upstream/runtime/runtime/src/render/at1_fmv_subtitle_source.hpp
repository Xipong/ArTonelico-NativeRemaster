#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_resource_selection.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>

namespace ps2::renderer::at1_fmv {

class SubtitleSource {
    struct Admission {
        std::uint64_t mount{};
        std::size_t component{};
    };
    std::array<Admission,104> admission_{};
    std::vector<subtitles::Movie> movies_;

    static std::vector<subtitles::Movie> load(std::string_view selected) {
        namespace selection = ::at1::resource_selection;
        const auto input = selection::select_utf8(selected);
        selection::verify(input,selection::Shape::file);
        std::vector<std::uint8_t> bytes(subtitles::max_pack_size+1);
        std::ifstream stream(input.path,std::ios::binary);
        if (!stream) throw std::runtime_error("cannot open subtitle pack");
        stream.read(reinterpret_cast<char *>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        if (stream.bad() || stream.gcount() > static_cast<std::streamsize>(subtitles::max_pack_size))
            throw std::runtime_error("cannot read bounded subtitle pack");
        bytes.resize(static_cast<std::size_t>(stream.gcount()));
        auto parsed = subtitles::parse(bytes);
        if (!parsed) throw std::runtime_error("subtitle pack format or ELF identity mismatch");
        return std::move(*parsed);
    }

public:
    // Call after the real disc mount and before EE starts (or with EE and GS
    // quiescent after a remount). Published Frame pointers borrow this storage.
    void prepare(std::string_view selected) noexcept {
        admission_ = {};
        movies_.clear();
        if (selected.empty()) return;
        const auto start = std::chrono::steady_clock::now();
        unsigned matched = 0;
        try {
            movies_ = load(selected);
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
                const bool match = declared && *declared == movie.sha;
                if (match) {
                    admission_[movie.record] = {member->mount,member->component};
                    ++matched;
                }
                std::fprintf(stderr,"[native-fmv-subtitles] record=%u source=%s\n",movie.record,
                             match ? "bound" : "original (SFD catalog identity mismatch)");
            } catch (const std::exception &error) {
                std::fprintf(stderr,"[native-fmv-subtitles] record=%u original: %s\n",movie.record,error.what());
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr,"[native-fmv-subtitles] original: %s\n",error.what());
        }
        std::fprintf(stderr,"[native-fmv-subtitles] prepared %u/%zu records, 0 bytes hashed, %.1f ms\n",
                     matched,movies_.size(),
                     std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }

    const subtitles::Movie *bound(unsigned record) const noexcept try {
        if (record >= admission_.size() || !admission_[record].component) return nullptr;
        const auto &admitted = admission_[record];
        // disc::find is an in-memory catalog lookup. Never do I/O or repair
        // a missing/stale admission on this frame path.
        const auto member = disc::find(std::string(retail_movie(record)->path));
        if (!member || member->mount != admitted.mount || member->component != admitted.component) return nullptr;
        const auto found = std::lower_bound(movies_.begin(),movies_.end(),record,
            [](const auto &movie, unsigned requested) { return movie.record < requested; });
        return found != movies_.end() && found->record == record ? &*found : nullptr;
    } catch (const std::exception &) { return nullptr; }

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
