#pragma once
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <exception>
#include <filesystem>
#include <string>

namespace ps2::host {
// Real external-ELF bootstrap seam, shared with the no-game loader tests.
// boot.elf is a host filename, not the guest executable name: SYSTEM.CNF owns
// argv[0] on cdrom0. Do not rename the retail disc entry to BOOT.ELF.
inline bool prepare_direct_disc(const std::string &program, std::string &disc_path,
                                std::string &guest_program, std::string &why) {
    why.clear();
    if (disc_path.empty()) {
        const auto candidate = os::path(program).parent_path() / "disc.at1pak";
        std::error_code error;
        if (std::filesystem::exists(candidate, error)) disc_path = os::utf8(candidate);
    }
    if (disc_path.empty()) return true; // legacy ELF-only tooling remains possible
    try {
        if (!disc::open(disc_path)) {
            why = "cannot open disc/game-data: " + disc_path;
            return false;
        }
        if (disc::is_native_data() && !disc::read_boot_program(guest_program, why)) return false;
        return true;
    } catch (const std::exception &e) {
        why = e.what();
        return false;
    }
}
} // namespace ps2::host
