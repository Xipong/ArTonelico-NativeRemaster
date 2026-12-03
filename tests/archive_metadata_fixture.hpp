#pragma once

#include "at1_archive_io.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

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
bool native_read_current(std::uint64_t) { return false; }
}
