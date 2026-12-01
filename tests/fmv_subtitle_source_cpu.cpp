// Real installed component paths and subtitle admission; no renderer or guest.
#include "game_data_boot.hpp"
#include "render/at1_fmv_subtitle_source.hpp"
#include <array>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <map>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace disc = ps2::disc;
using namespace ps2::renderer::at1_fmv;

#ifndef _WIN32
struct Read { ino_t inode; std::size_t size; off_t offset; };
std::vector<Read> reads;
extern "C" ssize_t __real_pread(int, void *, size_t, off_t);
extern "C" ssize_t __wrap_pread(int fd, void *out, size_t size, off_t offset) {
    struct stat st{};
    assert(!fstat(fd,&st));
    reads.push_back({st.st_ino,size,offset});
    return __real_pread(fd,out,size,offset);
}
#endif

void mount(const fs::path &layout) {
    std::string selected = ps2::os::utf8(layout), guest, why;
    assert(ps2::host::prepare_direct_disc(ps2::os::utf8(layout.parent_path()/"boot.elf"),selected,guest,why));
    assert(guest=="cdrom0:\\SLPS_256.04;1" && why.empty());
#ifndef _WIN32
    reads.clear();
#endif
}

void no_reads() {
#ifndef _WIN32
    assert(reads.empty());
#endif
}

void exact_reads(const fs::path &layout) {
#ifndef _WIN32
    std::map<ino_t,std::size_t> consumed;
    for (const auto &read : reads) {
        assert(read.size && read.size<=1u<<20);
        auto &used = consumed[read.inode];
        assert(read.offset==static_cast<off_t>(used));
        used += read.size;
    }
    for (const auto name : {"movies/AT_OP01.SFD","movies/OP/AVAN_AT.SFD"}) {
        const auto file = layout.parent_path()/name;
        struct stat st{};
        assert(!stat(file.c_str(),&st));
        assert(consumed.at(st.st_ino)==fs::file_size(file));
        consumed.erase(st.st_ino);
    }
    assert(consumed.empty()); // no unselected, absent or invalid-geometry track read
    reads.clear();
#else
    (void)layout;
#endif
}

void first_picture(const SubtitleSource &input, unsigned record, unsigned rate) {
    Frame frame{};
    frame.record=record;
    frame.source_picture=0;
    frame.source_rate=rate;
    const auto *track=input.find(frame);
    assert(track && track->record==record);
    std::vector<std::uint32_t> pixels(track->width*track->height,0x80000000);
    assert(subtitles::apply(*track,record,0,rate,track->width,track->height,pixels));
    assert(pixels[0]==0x80ffffff);
    frame.source_picture=track->frames;
    assert(!input.find(frame));
    frame.source_picture=0;
    frame.source_rate=0;
    assert(!input.find(frame));
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    assert(argc>=4);
    const std::string mode=ps2::os::utf8(fs::path(argv[1]));
    const fs::path one=argv[2], pack=argv[3];
    mount(one);
    SubtitleSource input;
    assert(!input.bound(35) && !input.bound(93)); // no lazy admission
    no_reads();
    if (mode=="retail") {
        input.prepare(ps2::os::utf8(pack));
#ifndef _WIN32
        reads.clear(); // actual reads are expected only in prepare
#endif
        assert(argc>=6);
        std::array<bool,104> expected{};
        for (int i=4; i<argc; ++i) expected.at(std::stoul(ps2::os::utf8(fs::path(argv[i]))))=true;
        for (unsigned i=0; i<expected.size(); ++i) assert(bool(input.bound(i))==expected[i]);
        no_reads();
        std::cout << "PASS full retail pack admission and read-only frame lookup\n";
        return 0;
    }
    assert(mode=="fixture" && argc==6);
    const fs::path two=argv[4], invalid=argv[5];
    const auto movie35 = *disc::find("movie/AT_OP01.sfd");
    const auto movie93 = *disc::find("movie/op/avan_at.sfd");
    assert(movie35.component && movie93.component && movie35.component!=movie93.component && movie35.mount==movie93.mount);
    input.prepare(ps2::os::utf8(pack));
    exact_reads(one);
    first_picture(input,35,24000);
    first_picture(input,93,30000);
    for (unsigned bad : {41u,94u,97u,104u}) assert(!input.bound(bad));
    no_reads();

    disc::close();
    assert(!input.bound(35) && !input.bound(93));
    mount(two); // byte-identical index and unchanged ordinals, but one physical SFD differs
    const auto replacement = *disc::find("movie/op/avan_at.sfd");
    assert(replacement.mount!=movie93.mount && replacement.component==movie93.component);
    assert(!input.bound(35) && !input.bound(93));
    no_reads();
    input.prepare(ps2::os::utf8(pack));
    exact_reads(two);
    first_picture(input,35,24000);
    assert(!input.bound(93));
    no_reads();

    input.prepare(ps2::os::utf8(invalid));
    assert(!input.bound(35));
    no_reads();
    input.prepare(ps2::os::utf8(pack));
    exact_reads(two);
    input.prepare({});
    assert(!input.bound(35));
    no_reads();
    std::cout << "PASS two components, first cue, chunked boot reads, no frame reads, remount, corrupt SFD and invalid pack fallback\n";
}
