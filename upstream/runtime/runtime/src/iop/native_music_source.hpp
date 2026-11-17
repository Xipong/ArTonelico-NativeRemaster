#pragma once
// Native source boundary shared by file replacements and stream producers.
// No filesystem, decoder, Cpu, CRI transport, audio device or implicit clock.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ps2::iop::native_music {
struct TrackKey { std::uint32_t archive, member; };
struct FrameLoop { std::uint64_t begin, end; }; // end-exclusive logical frames
struct TrackDescription {
    std::uint32_t sample_rate;
    std::uint16_t channels;
    std::uint64_t frame_count; // logical source length, before loop repetition
    std::optional<FrameLoop> loop;
    std::uint16_t source_bits=16; // delivery is signed PCM16; PCM24 is rounded
};

inline bool valid_stereo_source(const TrackDescription &source) noexcept {
    return source.sample_rate==48000 && source.channels==2 && source.frame_count &&
        (!source.loop || (source.loop->begin<source.loop->end && source.loop->end<=source.frame_count));
}

// Borrowed by consumers; must outlive them. All methods use one serialized
// producer owner. Reads may perform bounded work/I/O, never a device callback.
// A native extension may implement this without changing a decoder or transport.
class PcmSource {
public:
    static constexpr std::size_t max_block_frames=8192;
    virtual ~PcmSource()=default;
    // Metadata is a value snapshot, not a pointer into a mutable catalog.
    virtual std::optional<TrackDescription> describe(TrackKey) const=0;
    // Change monotonically whenever identity, metadata or sample content changes.
    // Consumers pin this revision for a cue; do not silently wrap or reuse it.
    virtual std::uint64_t revision() const noexcept=0;
    // Absolute playback-frame offset; looping is mapped by the source. No gain,
    // phase processing, resampling or hidden shared playback cursor. Equal,
    // disjoint nonempty L/R spans, at most max_block_frames. Failure must leave
    // both destinations unchanged; consumers additionally stage before publish.
    virtual bool replace(TrackKey,std::uint64_t frame_offset,
                         std::span<std::int16_t> left,std::span<std::int16_t> right)=0;
};
}
