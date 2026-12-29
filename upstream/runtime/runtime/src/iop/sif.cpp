#include "ee/kernel.hpp"
#include "iop/sif_protocol.hpp"

namespace ps2::sif {
namespace {
// The installed image owns its SIF library and reports completion inline.
constexpr Timing kTiming{};
constexpr std::uint32_t kSifLibraryVersion = 0;
constexpr std::uint32_t kRebootImageLimit = 16u << 20;
constexpr bool kFixedAsyncFileio = true;
}
}

#include "iop/sif_transport.inl"

namespace ps2::sif {
namespace {

void on_registered(std::uint32_t sid) {
    if (sid == 0x90000200u)
        ps2::kernel::wake_game_audio(ps2::kernel::GameAudioEvent::cinematic_device_ready);
}

void invalid_reboot_length() { throw std::runtime_error("Invalid IOP reboot command length"); }

bool prepare_reboot(const std::string &command) {
    constexpr std::string_view prefix = "rom0:UDNL ";
    if (!command.starts_with(prefix) || !read_reboot_image(command.substr(prefix.size())))
        throw std::runtime_error("Cannot initialize the installed IOP module image");
    return true;
}

void state_servers(ps2::state::Stream &s) {
    if (s.count(g_hle_servers.size()) != g_hle_servers.size())
        throw std::runtime_error("HLE RPC server count mismatch");
    for (auto &[id, host] : g_hle_servers) {
        auto saved_id = id;
        s.pod(saved_id);
        if (saved_id != id) throw std::runtime_error("HLE RPC server mismatch");
        s.pod(host.active);
    }
    s.vec(g_guest_servers);
    if (s.loading()) {
        std::set<std::uint32_t> endpoints;
        for (const auto &server : g_guest_servers)
            if (!endpoints.insert(server.sd).second) throw std::runtime_error("duplicate SIF endpoint");
    }
}

}

void state(ps2::state::Stream &s) {
    s.tag("sif");
    s.fields(g_mainaddr, g_msflag, g_smflag);
    s.pod(g_loadfile_version);
    s.map(g_iop_binds, [&s](IopBind &bind) { s.fields(bind.server, bind.deadline, bind.reported); });
    const auto request = [&s](Request &r) { state_request(s, r, false); };
    state_transport(s, state_servers, request, [](auto &) {});
    // RPC return stubs are installed by the current IOP boot.
    s.fields(g_iop_dma_id, g_ee_dma_id);
    s.pod(g_fileio_result);
}

}
