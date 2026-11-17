#pragma once
#include "native_cri_session.hpp"
#include "native_lossless_music.hpp"
#include <array>

namespace ps2::iop::native_music {
// Serialized producer owner. Does not own an audio device, guest clock or SIF.
// Session and catalog must outlive this object and must not be edited concurrently.
class LosslessStream final {
public:
    enum class State { Idle, Streaming, Draining, Stopping, Complete, Failed, LostLease };
    LosslessStream(native_cri::Session &, LosslessMusicCatalog &);
    LosslessStream(const LosslessStream &) = delete;
    LosslessStream &operator=(const LosslessStream &) = delete;
    // Start at explicit track frame0. Missing/invalid source returns false before
    // native mutation. Reuse only after complete/failed/lost lifecycle resolved.
    bool begin(TrackKey, std::uint32_t status_ee);
    // At most one 256-frame refill; caller advances/takes output with its real
    // clock. Backpressure leaves accepted_frames unchanged. Never call on device
    // callback: this method performs bounded file reads on the producer thread.
    void pump();
    // Real native controls for this stream's lease. False means unavailable or
    // another control/start ACK pending; caller may retry at a producer tick.
    // Pause stops file refills immediately after acceptance; buffered PCM drains.
    bool set_paused(bool);
    bool set_volume(std::uint32_t native_gain); // 0..255, not dB
    bool pause_requested() const { return paused_; }
    void stop();
    State state() const { return state_; }
    std::uint64_t submitted_frames() const { return cursor_; }
    struct Identity { TrackKey key; std::uint64_t token,catalog_revision; };
    // Read-only snapshot of this active producer, not proof of guest SIF ownership.
    std::optional<Identity> source_identity() const;
private:
    native_cri::Session &session_;
    LosslessMusicCatalog &catalog_;
    State state_=State::Idle;
    TrackKey key_{};
    std::uint64_t token_=0,cursor_=0,total_=0,catalog_revision_=0;
    bool looping_=false,paused_=false;
    std::array<std::int16_t,2048> left_{},right_{};
    std::array<std::int16_t,4096> pcm_{};
    bool read(std::uint32_t valid,std::uint32_t padded);
    bool owns_source();
    bool controls_available();
};
}
