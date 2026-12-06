// Pause only deallocation of one exact retired payload; use the real
// allocator, future, eviction and independent resident lookup otherwise.
#include "at1_archive_residency.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>

namespace {
std::atomic<const void *> target{};
std::atomic<bool> entered{}, released{};

void delay(void *address) {
    if (!address || address != target.load()) return;
    entered.store(true);
    entered.notify_one();
    released.wait(false);
}
}
extern "C" void __real__ZdlPv(void *);
extern "C" void __real__ZdlPvm(void *, std::size_t);
extern "C" void __wrap__ZdlPv(void *address) {
    delay(address);
    __real__ZdlPv(address);
}
extern "C" void __wrap__ZdlPvm(void *address, std::size_t size) {
    delay(address);
    __real__ZdlPvm(address, size);
}

int main() {
    using namespace ps2::at1::archive_residency;
    for (unsigned admission_bytes : {8, 16, 0}) {
        Cache cache(3, 16);
        auto get = [&](unsigned ordinal, unsigned bytes = 8) {
            return cache.acquire(ordinal, bytes, [] {}, [=](auto *dest) {
                std::fill_n(dest, bytes, std::uint8_t(ordinal + 1));
            });
        };
        auto victim = get(0);
        auto retained = get(1);
        entered = released = false;
        target = victim->data();
        victim.reset();
        auto writer = std::async(std::launch::async, [&] {
            if (admission_bytes) {
                auto added = get(2, admission_bytes);
                assert(added->front() == 3);
            } else {
                try {
                    cache.acquire(0, 8, [] { throw std::runtime_error("changed"); }, [](auto *) {});
                    assert(false);
                } catch (const std::runtime_error &) {}
            }
        });
        entered.wait(false);
        auto reader = std::async(std::launch::async, [&] { return get(1); });
        const bool completed = reader.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        released = true;
        released.notify_all();
        writer.get();
        assert(reader.get() == retained && completed);
        assert(cache.resident_bytes() == (admission_bytes ? 16 : 8));
        target = nullptr;
    }
}
