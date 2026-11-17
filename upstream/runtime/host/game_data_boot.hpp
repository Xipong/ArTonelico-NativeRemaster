#pragma once
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <exception>
#include <filesystem>
#include <string>
#include <utility>

namespace ps2::host {
// Real external-ELF bootstrap seam, shared with the no-game loader tests.
// boot.elf is a host filename, not the guest executable name: SYSTEM.CNF owns
// argv[0] on cdrom0. Do not rename the retail disc entry to BOOT.ELF.
inline bool prepare_direct_disc(const std::string &program, std::string &disc_path,
                                std::string &guest_program, std::string &why) {
    disc::close();
    why.clear();
    try {
        if (disc_path.empty()) disc_path = os::utf8(os::path(program).parent_path() / "disc.at1layout");
        if (!disc::open(disc_path)) {
            why = "cannot mount " + disc_path + "; supply imported disc.at1layout component data";
            return false;
        }
        std::string boot_program;
        if (disc::read_boot_program(boot_program, why)) {
            guest_program = std::move(boot_program);
            return true;
        }
    } catch (const std::exception &e) {
        why = e.what();
    }
    disc::close();
    return false;
}
} // namespace ps2::host
