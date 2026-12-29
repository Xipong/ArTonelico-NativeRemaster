#include "iop/cdvdfsv_installed.hpp"
#include "at1_movie_read_source.hpp"
#include "ps2/state.hpp"

namespace ps2::iop::kernel {
namespace {

struct MovieReads {
    static constexpr auto claim = at1_movie_read_source::claim;
    static constexpr auto owner = at1_movie_read_source::owner;
    static constexpr auto source = at1_movie_read_source::source;
    static constexpr auto canceled = at1_movie_read_source::canceled;
    static constexpr auto finish = at1_movie_read_source::finish;
};

} // namespace

void install_cdvdfsv() {
    cdvdfsv::Rpc<cdvdfsv::InstalledMedia<MovieReads>>::install();
}

void cdvdfsv_state(ps2::state::Stream &s) {
    auto &stream = cdvdfsv::stream;
    s.tag("cdvdfsv");
    s.fields(stream.active, stream.position, stream.capacity, stream.banks);
}

} // namespace ps2::iop::kernel
