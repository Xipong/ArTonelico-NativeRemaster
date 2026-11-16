#pragma once
// Opt-in native CRI control-plane adapter. No device/output or global server ownership.
#include "sif.hpp"
#include "bozo/native/compiled_libraries.h"
#include <functional>
#include <memory>
#include <span>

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
    bool ready() const;
    std::uint64_t native_calls() const;
    // Drops this session's tasks/RPCs only. Never touches global SIF or SPU state.
    void reset();
private:
    std::uint64_t generation_ = 0;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool control(std::uint32_t method,std::uint32_t args,std::uint32_t bytes,
                 std::uint32_t result,std::uint32_t result_bytes);
};
}
