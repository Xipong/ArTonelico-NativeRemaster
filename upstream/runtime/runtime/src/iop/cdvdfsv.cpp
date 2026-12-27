#include "iop/cdvdfsv.hpp"
#include "at1_movie_read_source.hpp"
#include "ps2/state.hpp"

namespace ps2::iop::kernel {
namespace {

struct InstalledMedia {
    static constexpr auto access = ps2::ram_access_range;
    static constexpr auto write = ps2::copy_to_ram;

    static auto find(const std::string &name, int) { return disc::find(name); }
    static std::uint32_t layer1_start() { return 0; }
    static std::uint32_t error() { return disc_error(); }
    static bool seek() { return true; } // no pending work for an installed file
    static std::uint64_t retry_cycles() { return kSlice; }

    static void issue(Job job, cdvdfsv::ReadSource source) {
        if (job.kind == kJobFsvRead && source == cdvdfsv::ReadSource::disc) {
            set_disc_error(0);
            job.d = at1_movie_read_source::claim(job.a, job.b, job.c);
        }
        // First check at the next unmasked IOP dispatch.
        schedule(now(), job);
        if (!job.d) return stage_disc_read(job);
        if (const auto *owner=at1_movie_read_source::owner(job.d,job.a,job.b,job.c))
            stage_disc_read(job,at1_movie_read_source::source(*owner,job.a,job.b));
    }

    static bool publish(const Job &job) {
        if (job.kind == kJobFsvIopRead) {
            complete_iop_disc_read(job);
            return true;
        }
        const auto bytes = static_cast<std::size_t>(job.b) * disc::kSector;
        const auto publish = cdvdfsv::ee_sink(job, write);
        if(job.d) {
            const auto *owner=at1_movie_read_source::owner(job.d,job.a,job.b,job.c);
            if(!owner) {
                discard_disc_read(job);
                if(!at1_movie_read_source::canceled(job.d))set_disc_error(0x30);
            } else if(bytes) {
                if (!movie_read_ready(job)) return false;
                std::unique_ptr<std::uint8_t[]> data;
                try {
                    data=await_disc_read(job);
                    if(!data) {
                        data=std::make_unique_for_overwrite<std::uint8_t[]>(bytes);
                        at1_movie_read_source::source(*owner,job.a,job.b).read(data.get());
                    }
                } catch(const std::exception &) {
                    data.reset();
                    set_disc_error(0x30); // SCECdErREAD
                }
                if(data)publish(0,data.get(),bytes);
            }
            at1_movie_read_source::finish(job.d);
            return true;
        }
        if (auto data=await_disc_read(job)) publish(0,data.get(),bytes);
        else if (bytes)
            disc::read_sectors(job.a, job.b, publish);
        return true;
    }
};

} // namespace

void install_cdvdfsv() {
    cdvdfsv::Rpc<InstalledMedia>::install();
}

void cdvdfsv_state(ps2::state::Stream &s) {
    auto &stream = cdvdfsv::stream;
    s.tag("cdvdfsv");
    s.fields(stream.active, stream.position, stream.capacity, stream.banks);
}

} // namespace ps2::iop::kernel
