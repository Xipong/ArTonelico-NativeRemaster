#pragma once
#include "at1_text_overlay.hpp"
#include <functional>

namespace ps2::at1_text {
// Bounded source container; offset/size refer to RPK bytes, not ISO sectors.
// Reader returns true only when it filled the entire requested span.
using SourceChunkSink = std::function<void(std::span<const std::uint8_t>)>;
struct SourceReader {
    std::uint64_t size{};
    std::function<bool(std::uint64_t, std::span<std::uint8_t>)> read;
    // Optional synchronous complete byte stream for installed split files.
    // It supplies actual bytes (never a trusted digest); the hasher checks the
    // exact emitted length. Spans expire on callback return. Errors propagate.
    std::function<void(std::span<std::uint8_t>, const SourceChunkSink &)> scan{};
};
// Optional editable text belongs to cold-start source configuration.
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               const std::filesystem::path &rpk, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits);
// Same binding/byte validation as the file API; no extraction or source writes.
bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               const SourceReader &rpk, Mode mode, const NativeFontConfig &font,
               std::string &error, const std::filesystem::path &edits = {});
}
