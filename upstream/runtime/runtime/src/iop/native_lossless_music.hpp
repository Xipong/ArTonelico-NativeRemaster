#pragma once
// Native PCM source: PCM16 exact, PCM24 rounded into existing PCM16 mixer.
// No transport/device/guest-state ownership.
#include <compare>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ps2::iop::native_music {
struct TrackKey {
    std::uint32_t archive, member;
    auto operator<=>(const TrackKey&) const = default;
};
struct FrameLoop { std::uint64_t begin, end; }; // end-exclusive logical frames
struct TrackDescription {
    std::uint32_t sample_rate;
    std::uint16_t channels;
    std::uint64_t frame_count; // logical source length, before loop repetition
    std::optional<FrameLoop> loop;
    std::uint16_t source_bits=16; // delivery is signed PCM16; PCM24 is rounded
};
struct SourceWindow { std::uint64_t begin, end; }; // end-exclusive physical source frames
struct TrackEntry {TrackKey key;TrackDescription description;};
class LosslessMusicCatalog final {
public:
    static constexpr std::size_t max_block_frames = 8192;
    static constexpr std::size_t max_open_sources = 4;
    std::size_t active_reader_count() const; // scalar diagnostic, no I/O
    LosslessMusicCatalog();
    ~LosslessMusicCatalog();
    LosslessMusicCatalog(const LosslessMusicCatalog&) = delete;
    LosslessMusicCatalog& operator=(const LosslessMusicCatalog&) = delete;
    // Explicit stable AFS identity, never a transient handle/address. PCM16/24 stereo
    // 48 kHz RIFF/WAVE or native FLAC only. Reject duplicates and invalid bounds.
    // Optional window maps logical frame zero to a physical source frame. Loop
    // coordinates are relative to this window; no samples are padded or resampled.
    // Registration closes its probe; producer reads use at most four open sources.
    // Never call from the device callback. No lossy transcoding/resampling.
    bool add(TrackKey, const std::filesystem::path&, std::optional<FrameLoop> = {},
             std::optional<SourceWindow> = {});
    // Fill a private playback chunk. A failed read can leave a partial chunk
    // in scratch; the producer publishes it only after the entire read succeeds.
    bool read_interleaved(TrackKey, std::uint64_t frame_offset, std::span<std::int16_t> samples) const;
    // Serialized producer-thread operation (file I/O, not real-time safe).
    // Offset is an absolute playback frame supplied by the lifecycle owner; loops
    // map deterministically, so seek/restart needs no hidden cursor reset.
    // Failed reads leave both destinations unchanged.
    // No gain, channel mixing or phase processing. Caller owns transitions/volume.
    bool replace(TrackKey, std::uint64_t frame_offset,
                 std::span<std::int16_t> left, std::span<std::int16_t> right) const;
    // Explicit offline preflight, not a device callback or a playback guarantee.
    // Reads the selected source window once, WITHOUT looping (including its tail).
    // Bounded memory; closes this reader on success/failure.
    // frames_verified is the successfully decoded prefix, not an exact fault index.
    bool verify_pcm(TrackKey, std::uint64_t *frames_verified=nullptr);
    // Transactional V3 manifest load; relative files stay under its directory.
    bool load_manifest(const std::filesystem::path&, std::string *error=nullptr);
    std::vector<TrackEntry> tracks() const; // metadata snapshots; no file I/O
    // Snapshot of validated metadata, without file I/O or a shared mutable cursor.
    // Registration and reads still require the same serialized owner. A later
    // file read can fail even when metadata exists; handle replacement failure.
    std::optional<TrackDescription> describe(TrackKey) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
