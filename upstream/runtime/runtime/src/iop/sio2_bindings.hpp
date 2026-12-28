#pragma once

#include "iop/sio2_device.hpp"
#include "iop/card_filesystem.hpp"
#include "at1_native_controller.hpp"
#include "ps2/system.hpp"
#include <cstdio>

namespace ps2::iop::sio2::bindings {

using at1_native_controller::sample;
using at1_native_controller::drive_motors;

inline void reset_ports() {
    for(unsigned port=0;port<2;++port)drive_motors(port,false,0);
}

inline void transport_state(ps2::state::Stream &s,Transport &bus) {
    static_assert(sizeof(Pad)==12 && sizeof(Dma)==16);
    s.fields(bus.config,bus.index,bus.stat);
    s.vec(bus.in);
    s.deque(bus.out);
    s.pod(bus.pads);
    if(s.loading())at1_native_controller::neutralize_ports();
    s.pod(bus.dma);
}

// Even a dangling recovery link or unreadable directory is evidence against a clean install. Leave all such files to the
// existing recovery workflow. Our own abandoned staging names can be ignored, but are never reused or removed on startup.
inline bool no_card_history(const std::filesystem::path &card) {
    namespace fs = std::filesystem;
    std::error_code error;
    for (fs::directory_iterator it(card.parent_path(), error), end; !error && it != end; it.increment(error)) {
        std::string name = os::utf8(it->path().filename());
#ifdef _WIN32
        for (char &c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
#endif
        if (name.starts_with("card.") && name != "card.ps2.lock" && !name.starts_with("card.ps2.pc-init-")) return false;
    }
    return !error;
}

// The default PC card can be created only on a clean installation.
inline bool mount_card(CardMount &mount,const std::string &named) {
    const auto target = os::path(named);
    const bool pc_default = !g_options.user_data_dir.empty() && target.is_absolute() &&
                 target == os::path(g_options.user_data_dir) / "card.ps2";
    if (pc_default && (!os::path_without_links(target) || !os::path_without_links(os::path(named + ".lock")))) {
        std::fprintf(stderr, "[mc] default PC card or lock path cannot be used safely; no card is mounted: %s\n", named.c_str());
        return false;
    }
    if(!mount.open(named,pc_default))return false;
    auto &got=mount.status;
    auto &why=mount.why;
    auto &data=mount.data;
    if (pc_default && got == CardFile::missing) {
        if (!os::path_without_links(target) || !no_card_history(target)) {
            std::fprintf(stderr, "[mc] default card is missing, but its path or neighboring card files need attention; no card is created: %s\n", named.c_str());
            return false;
        }
        data = card::formatted_card();
        if (!os::create_file_once(target, data.data(), data.size(), why)) {
            std::fprintf(stderr, "[mc] cannot safely create the default PC card; no card is mounted: %s (%s)\n", named.c_str(), why.c_str());
            return false;
        }
        got = CardFile::good;
        std::fprintf(stderr, "[mc] created an empty formatted PC card: %s\n", named.c_str());
    }
    if (got == CardFile::unusable) {
        std::fprintf(stderr, "[mc] cannot read %s (%s); no card is mounted\n", named.c_str(), why.c_str());
        return false;
    }
    if(got==CardFile::damaged || got==CardFile::empty_with_backups) {
        std::fprintf(stderr,"[mc] damaged card %s (%s) could not be restored; no card is mounted\n",
                     named.c_str(),why.c_str());
        return false;
    }
    return true;
}

} // namespace ps2::iop::sio2::bindings
