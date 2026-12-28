#include "iop/cdvd_media.inl"
#include "iop/cdvd_read_ahead.hpp"
#include "../at1_io_tail.hpp"
#include "load_stats.hpp"
#include "ps2/at1_hitch_history.hpp"

namespace ps2::iop::kernel {
namespace {

struct InstalledMedia {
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
cdvd::ReadAhead<InstalledMedia> g_read_ahead;

}

void complete_iop_disc_read(const Job &job) {
    if (auto data=await_disc_read(job)) publish_read(job.c,data.get(),std::size_t(job.b)*disc::kSector);
    else read_disc_to_iop(job.a,job.b,job.c);
}

bool movie_read_ready(const Job &job) { return g_read_ahead.ready(job); }
void stage_disc_read(const Job &job) { g_read_ahead.begin(job); }
void stage_disc_read(const Job &job,disc::NativeRead source) { g_read_ahead.begin(job,std::move(source)); }
void discard_disc_read(const Job &job) { if(g_read_ahead.matches(job))g_read_ahead.reset(); }
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &job) { return g_read_ahead.take(job); }
namespace {

void issue_read(const Job &job) {
    schedule(now(), job);
    stage_disc_read(job);
}

}

void install_cdvd() {
    g_read_ahead.reset();
    cdvd::install<issue_read, [](const Job &job) {
        complete_iop_disc_read(job);
        return true;
    }>();
    cdvd::install_control(def);
    cdvd::install_status(def);
    def("cdvdman", 61, "sceCdStStop", fixed_result<1>);
}

void cdvd_state(ps2::state::Stream &s) {
    if (s.loading()) g_read_ahead.reset();
    cdvd::state(s);
}

} // namespace ps2::iop::kernel
