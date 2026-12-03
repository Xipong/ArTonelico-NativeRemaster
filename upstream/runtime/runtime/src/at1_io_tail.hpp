#pragma once

#include "ps2/at1_hitch_history.hpp"

// Diagnostic journal owned by the EE thread, not by the render/window owner.
// Keep clocks on the native source ACK's steady-clock axis; flush only after run.
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace ps2::at1_io_tail {
using Clock = std::chrono::steady_clock;
using Frame = std::uint64_t (*)();
constexpr unsigned max_windows = 4, max_width = 16;
struct Range { std::uint64_t first{}, last{}; };
using Selection = std::array<Range, max_windows>;

inline Selection parse(std::string_view text) {
    const auto number = [](std::string_view s, std::uint64_t &n) {
        if (s.empty()) return false;
        const auto end = s.data() + s.size();
        const auto result = std::from_chars(s.data(), end, n);
        return result.ec == std::errc{} && result.ptr == end;
    };
    Selection chosen{};
    for (unsigned i = 0; i < chosen.size(); ++i) {
        const auto comma = text.find(',');
        const auto token = text.substr(0, comma);
        const auto colon = token.find(':');
        auto &[first, last] = chosen[i];
        if (colon == token.npos || !number(token.substr(0, colon), first) ||
            !number(token.substr(colon + 1), last) || !first || last < first ||
            last - first >= max_width || (i && first <= chosen[i - 1].last)) return {};
        if (comma == text.npos) return chosen;
        text.remove_prefix(comma + 1);
    }
    return {};
}

inline long long ns(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}
struct Interval { long long begin{}, end{}; };
struct Read {
    const char *kind;
    unsigned long long ee, disc_byte, bytes;
    Interval time;
    std::array<char, 96> member;
};
struct Decode {
    unsigned calls{}, starved{};
    Interval envelope, longest;
    long long total{};
};
struct Journal {
    Frame frame;
    Selection selection;
    std::array<Read, 256> reads{};
    std::array<Decode, max_windows * max_width> decode{};
    unsigned used = 0;
    bool overflow = false;
    int slot(std::uint64_t ee) const {
        for (unsigned i = 0; i < selection.size() && selection[i].first; ++i) {
            const auto [first, last] = selection[i];
            if (first <= ee && ee <= last) return static_cast<int>(i * max_width + ee - first);
        }
        return -1;
    }
};
inline thread_local std::unique_ptr<Journal> journal;

inline void start(Frame frame) {
    if (journal) return;
    const char *text = std::getenv("AT1_NATIVE_IO_TRACE");
    if (text) {
        const auto selection = parse(text);
        if (selection[0].first) journal.reset(new Journal{frame, selection});
    }
}

struct ReadScope {
    Read *row = nullptr;
    hitch_history::Scope history;
    ReadScope(const char *kind, std::uint64_t disc_byte, std::size_t bytes, std::string_view member = {})
        : history(kind, "native-io", 0, disc_byte, bytes, std::chrono::milliseconds(1)) {
        if (!journal) return;
        const auto ee = journal->frame();
        if (journal->slot(ee) < 0) return;
        if (journal->used == journal->reads.size()) { journal->overflow = true; return; }
        row = &journal->reads[journal->used++];
        row->kind = kind;
        row->ee = ee;
        row->disc_byte = disc_byte;
        row->bytes = bytes;
        member.copy(row->member.data(), row->member.size() - 1);
        row->time.begin = ns(Clock::now());
    }
    ReadScope(const ReadScope &) = delete;
    void bytes_read(std::size_t bytes) { if (row) row->bytes = bytes; }
    ~ReadScope() { if (row) row->time.end = ns(Clock::now()); }
};

// IPU commands are too frequent to log individually. Keep the exclusive sum,
// the longest command interval, and its frame bucket's first/last sample.
struct DecodeScope {
    Decode *row = nullptr;
    long long begin{};
    DecodeScope() {
        if (!journal) return;
        const auto slot = journal->slot(journal->frame());
        if (slot < 0) return;
        row = &journal->decode[static_cast<unsigned>(slot)];
        begin = ns(Clock::now());
    }
    DecodeScope(const DecodeScope &) = delete;
    void record_starvation() { if (row) ++row->starved; }
    ~DecodeScope() {
        if (!row) return;
        const auto end = ns(Clock::now());
        if (!row->calls++) row->envelope.begin = begin;
        row->envelope.end = end;
        row->total += end - begin;
        if (end - begin > row->longest.end - row->longest.begin) row->longest = {begin, end};
    }
};

inline void finish(std::FILE *out) {
    if (!journal) return;
    std::fprintf(out, "[at1-native-io] begin through_ee=%llu read_overflow=%d\n",
                 static_cast<unsigned long long>(journal->frame()), int(journal->overflow));
    for (const auto &range : journal->selection) {
        if (!range.first) break;
        std::fprintf(out, "[at1-native-io] window first=%llu last=%llu\n",
                     static_cast<unsigned long long>(range.first), static_cast<unsigned long long>(range.last));
        for (unsigned i = 0; i <= range.last - range.first; ++i) {
            const auto frame = range.first + i;
            const auto &d = journal->decode[static_cast<unsigned>(journal->slot(frame))];
            if (d.calls) std::fprintf(out, "[at1-native-io] kind=ipu-command ee=%llu calls=%u starved=%u total_ns=%lld begin=%lld end=%lld longest_begin=%lld longest_end=%lld\n",
                static_cast<unsigned long long>(frame), d.calls, d.starved, d.total, d.envelope.begin,
                d.envelope.end, d.longest.begin, d.longest.end);
        }
    }
    for (unsigned i = 0; i < journal->used; ++i) {
        const auto &r = journal->reads[i];
        std::fprintf(out, "[at1-native-io] kind=%s ee=%llu disc_byte=%llu bytes=%llu begin=%lld end=%lld member=%s\n",
            r.kind, r.ee, r.disc_byte, r.bytes, r.time.begin, r.time.end, r.member.data());
    }
    std::fprintf(out, "[at1-native-io] end reads=%u\n", journal->used);
    journal.reset();
}
} // namespace ps2::at1_io_tail
