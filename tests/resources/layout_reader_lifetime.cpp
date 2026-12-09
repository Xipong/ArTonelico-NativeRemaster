// Control a single positioned read while replacing the mount it came from.
#include "at1_game_data_layout.hpp"

#include <cassert>
#include <future>
#include <semaphore>
#include <string>
#include <unistd.h>

namespace {
std::binary_semaphore reached(0), release_read(0);
thread_local bool hold = false;
}
extern "C" ssize_t __real_pread(int, void *, size_t, off_t);
extern "C" ssize_t __wrap_pread(int fd, void *out, size_t size, off_t offset) {
    if (hold) {
        hold = false;
        reached.release();
        release_read.acquire();
    }
    return __real_pread(fd, out, size, offset);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    ps2::at1::data::Layout layout;
    std::string why;
    assert(layout.open(argv[1], why));
    const auto lookup = [&] {
        const auto info = layout.find("cDrOm0:\\slps_256.04;1");
        assert(info && info->sector == 0 && info->size == 2048 && !info->directory &&
               info->component == 1 && !info->mount && !info->movie);
        return layout.open_component(info->component - 1);
    };
    auto read = [&] {
        char byte{};
        lookup().read(0, &byte, 1);
        return byte;
    };
    const auto held = lookup();
    assert(held.read && held.size == 2048);
    assert(!layout.open_component(1).read);
    auto held_byte = [&] {
        char byte{};
        held.read(0, &byte, 1);
        return byte;
    };
    auto pending = std::async(std::launch::async, [&] { hold = true; return held_byte(); });
    reached.acquire();
    assert(layout.open(argv[2], why));
    assert(read() == 'B' && held_byte() == 'A');
    release_read.release();
    assert(pending.get() == 'A');

    auto replace = std::async(std::launch::async, [&] { hold = true; return layout.open(argv[1], why); });
    reached.acquire(); // new index has not yet been admitted
    assert(read() == 'B');
    release_read.release();
    assert(replace.get() && read() == 'A');

    auto sector = layout.prepare_file_sectors(0, 1);
    assert(sector);
    assert(!layout.open(std::string(argv[1]) + ".missing", why));
    assert(!layout.component_count() && !layout.find("SLPS_256.04"));
    assert(!layout.open_component(0).read);
    assert(held_byte() == 'A');
    held.read(held.size, nullptr, 0);
    bool refused = false;
    try { held.read(held.size, nullptr, 1); } catch (const std::runtime_error &) { refused = true; }
    assert(refused);
    char saved[2048];
    sector(saved);
    assert(saved[0] == 'A');
}
