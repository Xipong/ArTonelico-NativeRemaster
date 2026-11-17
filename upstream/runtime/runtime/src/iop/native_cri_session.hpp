#pragma once
// Opt-in native CRI session. No device or global server ownership.
#include "sif.hpp"
#include <functional>
#include <array>
#include <memory>
#include <span>
#include <utility>

namespace bozo::native::irx { struct Image; }

namespace ps2::iop::native_music { class LosslessMusicCatalog; struct TrackKey; }

namespace ps2::iop::native_cri {
class Session final : public std::enable_shared_from_this<Session> {
public:
    static constexpr std::uint32_t server_id = 0x90000200u;
    using Clock = std::function<std::uint64_t()>;
    Session(std::span<std::uint8_t> ee_ram, Clock clock);
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
    // Only admitted linked images may start; owns a copy of image bytes thereafter.
    void start(bozo::native::irx::Image image);
    // Same ABI consumed by sif::register_hle_server. Obtaining it does NOT register
    // or replace an existing server. Caller must qualify handoff/save-state first.
    ps2::sif::HleServer control_handler();
    // Opaque identity, never a guest/native pointer. Shared buffer is not a PCM channel.
    class Transport {
    public:
        std::uint32_t payload_bytes() const { return payload_bytes_; }
    private:
        friend class Session;
        std::weak_ptr<Session> owner_;
        std::uint64_t generation_, serial_;
        std::uint32_t payload_bytes_;
        Transport(std::weak_ptr<Session> owner,std::uint64_t generation,std::uint64_t serial,std::uint32_t bytes)
            : owner_(std::move(owner)),generation_(generation),serial_(serial),payload_bytes_(bytes) {}
    };
    Transport open_transport(std::uint32_t slot, std::uint32_t ee_buffer, std::uint32_t total_bytes);
    bool close_transport(Transport transport);
    std::size_t transport_count() const;
    // Actual native output lifecycle, currently qualified with silence/no streams.
    // The session remains the sole PCM owner; this never attaches a device.
    struct OutputState {
        std::array<bool,2> playing;
        std::array<std::uint32_t,2> byte_offset;
        std::uint64_t frames, halves;
    };
    void initialize_outputs_48k();
    void start_output(std::uint32_t channel);
    void stop_output(std::uint32_t channel);
    void shutdown_outputs();
    OutputState advance_outputs();
    std::size_t take_pcm(std::span<std::int16_t> stereo);
    enum class SourceState { Idle, AwaitingStart, Playing, AwaitingControl, AwaitingStop, Paused };
    // Bounded single-fill mono 48k source through the real queue/command protocol.
    // status_ee is an exclusive aligned 2176-byte EE status lease until stop ack.
    // All Session operations and that RAM lease require one serialized owner.
    void begin_mono_pcm(std::span<const std::int16_t> samples, std::uint32_t status_ee);
    // Interleaved L/R PCM16, 48 kHz. Independent queues and native hard L/R
    // routing: no downmix or phase inversion. Native integer mixer gain remains
    // (not bit-perfect output). Same bounded 256..2048 frame quanta.
    void begin_stereo_pcm(std::span<const std::int16_t> interleaved, std::uint32_t status_ee);
    // Explicit producer-thread, single-fill file source. False leaves the session
    // unchanged (missing asset/EOF/I/O failure), so the caller may use original PCM.
    // No automatic game track binding, frame clock inference or device takeover.
    bool begin_lossless_pcm(native_music::LosslessMusicCatalog &, native_music::TrackKey,
                            std::uint64_t frame_offset, std::uint32_t frames,
                            std::uint32_t status_ee);
    // Opaque monotonically changing lease: reset/reopen invalidates old producers.
    std::uint64_t source_token() const;
    // Non-mutating producer lease check. A requested stop revokes immediately,
    // including while an earlier start/control ACK is still pending.
    bool source_lease_active(std::uint64_t token) const;
    // Whole 256-frame stereo chunk or backpressure(false); never partial L/R.
    bool refill_stereo_pcm(std::uint64_t token,std::span<const std::int16_t> interleaved);
    // Explicit producer-thread file refill, exactly 256 frames. Caller's offset
    // advances only after true. Missing/short source or queue backpressure returns
    // false without publishing either channel. Stale/stopped leases throw before
    // file I/O. No automatic game binding, source cursor or global SIF takeover.
    enum class FileRefillResult { Accepted, Backpressure, MissingSource, EndOfSource, PartialTail, ReadFailure };
    // Explicit result for producer scheduling. Only Backpressure is a queue retry;
    // EOF/tail do not stop output, pad samples, or advance any source cursor.
    FileRefillResult try_refill_lossless_pcm(std::uint64_t token,native_music::LosslessMusicCatalog &,
                                           native_music::TrackKey,std::uint64_t frame_offset);
    bool refill_lossless_pcm(std::uint64_t token,native_music::LosslessMusicCatalog &,
                             native_music::TrackKey,std::uint64_t frame_offset);
    // Asynchronous common stereo gain through the original slot-1 command.
    // Native scale 0..255, not dB. Hard L/R pan is retained. False means another
    // transport command awaits ACK; no mutation. Refill remains allowed while
    // gain is pending. Stop is serialized after that ACK; reset drops the lease.
    bool set_source_volume(std::uint64_t token, std::uint32_t volume);
    // Original opcode-2 run gate: pause keeps owned source queues intact.
    // ACK is control acceptance, not instantaneous silence at the audio device.
    // Already mixed output can drain. Equal 48-kHz PCM stereo is qualified;
    // no stream recreation, global output stop or independent clock is used.
    bool set_source_paused(std::uint64_t token, bool paused);
    void request_stop_source();
    SourceState source_state() const;
    std::array<std::uint32_t,2> queued_source_bytes();
    void request_stop_mono();
    SourceState mono_state() const;
    std::uint32_t queued_mono_bytes();

    bool ready() const;
    std::uint64_t native_calls() const;
    // Drops this session's tasks/RPCs only. Never touches global SIF or SPU state.
    void reset();
private:
    std::uint64_t generation_ = 0;
    std::uint64_t source_serial_ = 0;
    void require_stereo_source(std::uint64_t token) const;
    void begin_pcm(std::span<const std::int16_t>,std::uint32_t status_ee,std::uint32_t channels);
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool control(std::uint32_t method,std::uint32_t args,std::uint32_t bytes,
                 std::uint32_t result,std::uint32_t result_bytes);
};
}
