#pragma once

#include "at1_archive_io.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

// These resource-only fixtures never submit an optical read.
namespace ps2 {
void sync_iop() {}
namespace iop::kernel {
std::uint64_t now() { return 0; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
}
}

namespace ps2::disc {
std::optional<ArchiveMember> archive_member(std::string_view name) {
    for (unsigned ordinal = 0; ordinal < 2805; ++ordinal) {
        const auto row = 0x3e6d88 + 12 * ordinal;
        const auto *candidate = reinterpret_cast<const char *>(g_ram + ld32(row));
        if (name == candidate) return ArchiveMember{ordinal, ld32(row + 8)};
    }
    return {};
}
ArchiveRead prepare_archive_read(ArchiveMember) { return {}; }
std::function<void()> prepare_archive_warm(ArchiveMember) { return {}; }
std::uint64_t mount_revision() { return 1; }
bool native_read_current(std::uint64_t) { return false; }
}
