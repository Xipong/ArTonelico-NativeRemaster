#pragma once

#include <atomic>
#include <cstdio>
#include <string>
#include <string_view>

namespace ps2::host {

// The stderr pipe and F9 see the entire stream. Only the local copy needs a
// budget. Keep the start on disk and, near the limit, defer the last MiB until
// the pipe drains so that a verbose trace cannot displace the final reports.
class BoundedLog {
public:
    void record(std::FILE *file, std::string_view bytes) {
        if (!buffering_) {
            // End the prefix on a complete line. Bound the extension for a
            // writer that never sends a newline.
            auto prefix = bytes.substr(0, kHead + kExtension - written_);
            if (written_ + prefix.size() >= kHead) {
                const auto newline = prefix.find('\n', written_ < kHead ? kHead - written_ - 1 : 0);
                if (newline != prefix.npos) prefix = prefix.substr(0, newline + 1);
                buffering_ = newline != prefix.npos || written_ + prefix.size() == kHead + kExtension;
            }
            append(file, prefix);
            bytes.remove_prefix(prefix.size());
        }
        if (bytes.empty()) return;
        // The pump supplies at most 8 KiB at a time. Compact in large blocks,
        // not once per pipe read. No tail allocation on the normal path.
        if (bytes.size() > kTail) bytes.remove_prefix(bytes.size() - kTail);
        if (tail_.empty()) tail_.reserve(2 * kTail);
        if (tail_.size() + bytes.size() > 2 * kTail) tail_.erase(0, tail_.size() - kTail);
        tail_.append(bytes);
    }

    // Only the pump writes the deferred suffix. Complete this before
    // acknowledging a flush: terminal GPU errors call _Exit immediately.
    void flush(std::FILE *file) {
        if (tail_.empty()) return;
        std::string_view kept(tail_);
        // The first terminal report can itself be followed by more lines.
        const auto remaining = kLimit - kEmergency - written_;
        const auto room = remaining >= 2 * kTerminal ? remaining - kTerminal : remaining;
        if (kept.size() > room) {
            constexpr std::string_view gap = "\n[log] local log truncated (64 MiB limit). Full trace in launcher log or stderr.\n";
            if (room >= gap.size()) {
                append(file, gap);
                const auto newline = kept.find('\n', kept.size() - (room - gap.size()) - 1);
                if (newline == kept.npos) kept = {};
                else kept.remove_prefix(newline + 1);
            } else kept = {};
        }
        if (!kept.empty()) append(file, kept);
        tail_.clear();
    }

    // A stuck pump must not hold up the crash handler. The timeout path
    // appends directly, using a separate budget inside the same file limit.
    bool reserve_emergency(std::size_t count) {
        return count <= kEmergency && emergency_.fetch_add(count) <= kEmergency - count;
    }

private:
    static constexpr std::size_t kLimit = 64u << 20, kTail = 1u << 20, kHead = kLimit - kTail;
    static constexpr std::size_t kExtension = 64u << 10, kTerminal = 16u << 10, kEmergency = 16u << 10;

    void append(std::FILE *file, std::string_view bytes) {
        std::fwrite(bytes.data(), 1, bytes.size(), file);
        std::fflush(file);
        written_ += bytes.size();
    }

    std::size_t written_ = 0;
    bool buffering_ = false;
    std::string tail_;
    std::atomic<std::size_t> emergency_{0};
};

} // namespace ps2::host
