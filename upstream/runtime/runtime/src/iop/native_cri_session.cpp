#include "native_cri_session.hpp"
#include <stdexcept>
#include <algorithm>
#include <utility>

namespace ps2::iop::native_cri {
namespace {
std::uint64_t image_fingerprint(const bozo::native::irx::Image &image) {
    std::uint64_t value=0xcbf29ce484222325ull;
    for(auto byte:image.bytes) value=(value^byte)*0x100000001b3ull;
    return value;
}
std::uint64_t import_fingerprint(const bozo::native::irx::Image &image) {
    auto imports=image.imports;
    std::sort(imports.begin(),imports.end(),[](const auto&a,const auto&b){return a.address<b.address;});
    std::uint64_t value=0xcbf29ce484222325ull;
    const auto add=[&](std::uint8_t byte){value=(value^byte)*0x100000001b3ull;};
    for(const auto &entry:imports) {
        for(auto word:{entry.address,entry.ordinal}) for(unsigned n=0;n<4;++n)add(std::uint8_t(word>>(8*n)));
        for(unsigned char byte:entry.library)add(byte);
        add(0);
    }
    return value;
}
}

struct Session::Impl {
    std::span<std::uint8_t> ram;
    Clock clock;
    bozo::libs::Libraries services;
    std::unique_ptr<bozo::native::irx::CompiledLibraries> host;
    bool started = false, failed = false;
    Impl(std::span<std::uint8_t> memory, Clock now)
        : ram(memory), clock(std::move(now)), services(memory.data(), static_cast<std::uint32_t>(memory.size())) {
        if (memory.size() != (32u << 20) || !clock) throw std::invalid_argument("native CRI needs bounded EE RAM and an explicit clock");
        services.printOutput = false;
        host = std::make_unique<bozo::native::irx::CompiledLibraries>(services, 0x120000u);
    }
};
Session::Session(std::span<std::uint8_t> ram, Clock clock) : impl_(std::make_unique<Impl>(ram,std::move(clock))) {}
Session::~Session() = default;
bool Session::ready() const { return impl_->started && !impl_->failed; }
std::uint64_t Session::native_calls() const { return impl_->host->nativeCalls(); }
void Session::start(bozo::native::irx::Image image) {
    if (impl_->started || impl_->failed) throw std::logic_error("native CRI session must be reset before start");
    if (image.name != "cri_adxi.irx;1" || image.hash != 0x16db41d604cb7475ull ||
        image.base != 0x100000u || image.bytes.size() != 0x16200u ||
        image.entry != 0x10057cu || image.gp != 0x1157c0u || image.nativeLibsd || !image.exports.empty() ||
        image.imports.size() != 44 || image_fingerprint(image) != 0xb83b8e73ad5e44cdull ||
        import_fingerprint(image) != 0xd3965e01266ddfbfull)
        throw std::invalid_argument("unqualified native CRI image");
    try {
        impl_->services.setEeCycle(impl_->clock());
        impl_->host->advanceTo(impl_->services.eeCycles);
        const auto name = image.name;
        impl_->host->addImage(std::move(image));
        const auto result = impl_->host->startImage(name);
        if (result < 0 || !impl_->services.sif.servers.contains(server_id))
            throw std::runtime_error("native CRI startup did not publish its control RPC");
        impl_->started = true;
    } catch (...) { impl_->failed = true; throw; }
}
bool Session::control(std::uint32_t method,std::uint32_t args,std::uint32_t bytes,
                      std::uint32_t result,std::uint32_t result_bytes) {
    if (!ready()) throw std::logic_error("native CRI control session is not ready");
    // Qualified control-only boundary. Never admit streaming commands or fabricate
    // their replies while PCM ownership/save-state remain with the original path.
    if (method > 1 || bytes > 16 || result_bytes > bytes)
        throw std::invalid_argument("unqualified native CRI control request");
    bozo::libs::Guest guest(impl_->ram.data(), static_cast<std::uint32_t>(impl_->ram.size()));
    guest.in(args,bytes); guest.in(result,result_bytes); // preflight both before host mutation
    try {
        impl_->services.setEeCycle(impl_->clock());
        const bozo::libs::NativeRpcRequest request{method,args,bytes,result,result_bytes};
        impl_->services.sif.servers.at(server_id)(impl_->services,guest,request);
        return true; // actual synchronous return; SIF owns its normal reply scheduling
    } catch (...) { impl_->failed = true; throw; }
}
ps2::sif::HleServer Session::control_handler() {
    if (!ready()) throw std::logic_error("native CRI control session is not ready");
    const std::weak_ptr<Session> weak = shared_from_this();
    const auto generation = generation_;
    return [weak,generation](auto method,auto args,auto bytes,auto result,auto result_bytes) {
        const auto self = weak.lock();
        if (!self || self->generation_ != generation) throw std::runtime_error("native CRI session has expired");
        return self->control(method,args,bytes,result,result_bytes);
    };
}
void Session::reset() {
    auto replacement = std::make_unique<Impl>(impl_->ram,impl_->clock);
    impl_ = std::move(replacement);
    ++generation_;
}
}
