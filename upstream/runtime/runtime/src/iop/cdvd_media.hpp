#pragma once

#include "iop/cdvd_installed.hpp"
#include "at1_movie_read_source.hpp"
#include "../at1_io_tail.hpp"
#include "load_stats.hpp"
#include "ps2/at1_hitch_history.hpp"

namespace ps2::iop::kernel::cdvd {

struct DiscHooks {
    static constexpr auto claim = at1_movie_read_source::claim;
    static constexpr auto owner = at1_movie_read_source::owner;
    static constexpr auto source = at1_movie_read_source::source;
    static constexpr auto canceled = at1_movie_read_source::canceled;
    static constexpr auto finish = at1_movie_read_source::finish;

    using Source = disc::NativeRead;
    static constexpr auto sector_bytes = disc::kSector;
    static Source prepare(std::uint32_t lsn, std::uint32_t count) { return disc::prepare_sector_read(lsn, count); }
    static bool current(std::uint64_t mount) { return disc::native_read_current(mount); }
    static bool ready(const auto &result) { return disc::read_ready(result); }

    static auto await(std::uint32_t sector, std::size_t size, auto &result) {
        const cost::Timer time_it(cost::kDisc);
        if (cost::g_on) cost::g_disc_bytes += size;
        const at1_io_tail::ReadScope trace("disc-cdvd-await", std::uint64_t{sector} * disc::kSector, size);
        return result.get();
    }

    static void read(const Source &source, std::uint32_t sector, std::size_t bytes, void *out) {
        const hitch_history::Scope trace("disc-staged", "native-io", 0,
            std::uint64_t{sector} * disc::kSector, bytes, std::chrono::milliseconds(1));
        source.read(out);
    }
};

using Media = Installed<DiscHooks>;

} // namespace ps2::iop::kernel::cdvd
