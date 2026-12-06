#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_asset_input.hpp"
#include "at1_resource_selection.hpp"
#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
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

    struct Time {
        double wall_ms{}, cpu_ms{};
    };
    struct Stamp {
        std::chrono::steady_clock::time_point wall;
        double cpu_ms;

        static Stamp now() { return {std::chrono::steady_clock::now(),hitch::thread_cpu_ms()}; }
        Time since(const Stamp &start) const {
            return {std::chrono::duration<double,std::milli>(wall-start.wall).count(),cpu_ms-start.cpu_ms};
        }
    };
    struct EndingCost {
        unsigned record{};
        bool parsed{};
        std::size_t payload_bytes{}, matte_bytes{};
        Time time;
    };
    struct Preparation {
        // Adjacent phase boundaries also account for time spent in a failed phase.
        std::array<Stamp,5> marks{Stamp::now()};
        std::size_t phase{};
        std::array<EndingCost,3> endings{};
        std::size_t ending_count{};

        void advance() { marks[++phase]=Stamp::now(); }
        void finish() {
            const auto end=Stamp::now();
            while (phase+1<marks.size()) marks[++phase]=end;
        }
        Time elapsed(std::size_t i) const { return marks[i+1].since(marks[i]); }
    };

    static std::vector<subtitles::Movie> load(std::string_view selected, Preparation &cost,
                                               std::uint64_t &delivered, double &read_ms) {
        namespace selection = ::at1::resource_selection;
        const auto input = selection::select_utf8(selected);
        selection::verify(input,selection::Shape::file);
        const auto start = std::chrono::steady_clock::now();
        ::at1::asset_input::File file(input.path);
        const auto size = file.extent();
        if (size < 44 || size > subtitles::max_pack_size)
            throw std::runtime_error("subtitle pack size outside format bounds");
        cost.advance(); // selected, opened and sized
        const auto bytes = std::make_shared_for_overwrite<std::uint8_t[]>(size);
        file.read_exact(bytes.get(),size,delivered);
        if (file.extent() != size) throw std::runtime_error("subtitle pack extent changed during read");
        read_ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        cost.advance(); // read into owned storage and rechecked extent
        const auto ending = [&] {
            return [begin=Stamp::now(),&cost](const subtitles::Movie &movie, std::size_t consumed, bool valid) {
                auto &entry=cost.endings.at(cost.ending_count++);
                entry.time=Stamp::now().since(begin);
                entry.record=movie.record;
                entry.parsed=valid;
                entry.payload_bytes=consumed;
                // Retained views point directly into the validated package.
                if (movie.cast) for (const auto &matte : movie.cast->mattes) entry.matte_bytes+=matte.runs.size();
                if (movie.vocal) for (const auto &matte : movie.vocal->mattes) entry.matte_bytes+=matte.runs.size();
            };
        };
        auto parsed = subtitles::parse(bytes,static_cast<std::size_t>(size),ending);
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
        Preparation cost;
        unsigned matched = 0;
        std::uint64_t delivered = 0;
        double read_ms = 0;
        try {
            movies_ = load(selected,cost,delivered,read_ms);
            cost.advance(); // validated the complete package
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
        cost.finish();
        std::fprintf(stderr,"[native-fmv-subtitles] prepared %u/%zu records, 0 bytes hashed, pack_bytes=%llu read_ms=%.2f total_ms=%.2f\n",
                     matched,movies_.size(),static_cast<unsigned long long>(delivered),read_ms,
                     cost.marks.back().since(cost.marks.front()).wall_ms);
        const auto select=cost.elapsed(0), read=cost.elapsed(1), parse=cost.elapsed(2), bind=cost.elapsed(3);
        std::fprintf(stderr,"[native-fmv-prepare] select_open_wall_ms=%.3f select_open_cpu_ms=%.3f "
                     "payload_read_wall_ms=%.3f payload_read_cpu_ms=%.3f parse_wall_ms=%.3f parse_cpu_ms=%.3f "
                     "bind_wall_ms=%.3f bind_cpu_ms=%.3f\n",
                     select.wall_ms,select.cpu_ms,read.wall_ms,read.cpu_ms,parse.wall_ms,parse.cpu_ms,bind.wall_ms,bind.cpu_ms);
        for (std::size_t i=0; i<cost.ending_count; ++i) {
            const auto &entry=cost.endings[i];
            std::fprintf(stderr,"[native-fmv-prepare] ending=%u parsed=%u consumed_payload_bytes=%zu "
                         "encoded_matte_bytes=%zu wall_ms=%.3f cpu_ms=%.3f\n",entry.record,unsigned(entry.parsed),
                         entry.payload_bytes,entry.matte_bytes,entry.time.wall_ms,entry.time.cpu_ms);
        }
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
