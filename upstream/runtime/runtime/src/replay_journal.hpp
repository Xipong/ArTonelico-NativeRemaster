#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ps2::quick {

// Preserve v1 line order while a checkpoint waits for its immutable RAM slice.
// The temporary end record keeps its full input prefix replayable after a crash.
class ReplayJournal {
    struct Marker {
        std::uint64_t frame;
        std::size_t offset;
        std::fpos_t position{};
        bool written{};
    };
    std::deque<Marker> markers_;

public:
    std::string buffer;

    void checkpoint(std::uint64_t frame) {
        markers_.push_back({frame, buffer.size()});
        buffer += "e " + std::to_string(frame) + " --------\n";
    }

    bool complete(std::FILE *file, std::uint64_t frame, std::uint32_t hash) {
        if (markers_.empty() || markers_.front().frame != frame)
            throw std::logic_error("replay checkpoint out of order");
        char line[64];
        const auto size = static_cast<std::size_t>(std::snprintf(line, sizeof line, "h %llu %08x\n",
            static_cast<unsigned long long>(frame), static_cast<unsigned>(hash)));
        auto &marker = markers_.front();
        if (marker.written) {
            std::fpos_t tail{};
            // A short write still leaves an end record. Publish the checkpoint
            // tag only once all eight digits have reached the stream.
            line[0] = 'e';
            if (std::fgetpos(file, &tail) || std::fsetpos(file, &marker.position) ||
                std::fwrite(line, 1, size, file) != size || std::fsetpos(file, &marker.position) ||
                std::fputc('h', file) == EOF || std::fsetpos(file, &tail)) return false;
        } else {
            buffer.replace(marker.offset, size, line, size);
        }
        markers_.pop_front();
        return true;
    }

    bool flush(std::FILE *file) {
        std::size_t from = 0;
        const auto write_until = [&](std::size_t end) {
            const auto size = end - from;
            const auto written = std::fwrite(buffer.data() + from, 1, size, file);
            from = end;
            return written == size;
        };
        for (auto &marker : markers_) {
            if (marker.written) continue;
            if (!write_until(marker.offset) || std::fgetpos(file, &marker.position)) return false;
            marker.written = true;
        }
        if (!write_until(buffer.size()) || std::fflush(file)) return false;
        buffer.clear();
        return true;
    }
};

} // namespace ps2::quick
