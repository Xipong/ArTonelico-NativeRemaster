#pragma once

#include "ps2/os.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ps2 {

// Stereo 48 kHz PCM16. Refresh RIFF sizes once a second during capture so an
// interrupted run still has a playable prefix.
class PcmCapture {
public:
    PcmCapture() = default;
    PcmCapture(const PcmCapture &) = delete;
    PcmCapture &operator=(const PcmCapture &) = delete;
    ~PcmCapture() { close(); }
    bool open(const std::string &path) {
        if (file_) return false;
        file_ = os::open(path, "wb");
        if (!file_) {
            std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
            return false;
        }
        path_ = path;
        frames_ = synced_ = 0;
        header();
        return true;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        constexpr std::uint64_t max_frames = (0xFFFFFFFFull - 36) / 4;
        if (!file_ || frames > max_frames - frames_) return;
        frames_ += std::fwrite(samples, 4, frames, file_);
        if (frames_ - synced_ >= 48000) header();
    }
    bool close() {
        if (!file_) return false;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
        return true;
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

} // namespace ps2
