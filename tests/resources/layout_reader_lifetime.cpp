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
    auto read = [&] {
        char byte{};
        layout.read_component(0, 0, &byte, 1);
        return byte;
    };
    auto pending = std::async(std::launch::async, [&] { hold = true; return read(); });
    reached.acquire();
    assert(layout.open(argv[2], why));
    assert(read() == 'B');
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
    assert(layout.components().empty());
    char saved[2048];
    sector(saved);
    assert(saved[0] == 'A');
}
