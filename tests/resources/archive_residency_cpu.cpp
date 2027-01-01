#include "ps2/archive_residency.hpp"
#include "ps2/archive_lookahead.hpp"

#include <algorithm>
#include <atomic>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace ps2::archive_residency;
void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
template<class Fn> void rejects(Fn fn) {
    try { fn(); } catch (const std::runtime_error &) { return; }
    throw std::runtime_error("invalid archive read succeeded");
}
}

int main() try {
    {
        using namespace ps2::archive_lookahead;
        History<2048, 2, 2> history;
        constexpr Root a{1,8},b{2,8},c{3,8},d{4,8},other{7,8};
        for(unsigned pass=0;pass<2;++pass) {
            history.interrupt();
            check(!history.observe(1,a)[0] && !history.observe(1,b)[0],
                  "unconfirmed transition must not speculate");
            history.observe(1,c);history.observe(1,d);
        }
        history.interrupt();
        history.observe(1,a);
        const auto predicted=history.observe(1,b);
        check(predicted[0]==c && predicted[1]==d,
              "repeated route did not prepare the next two resources");
        check(history.observe(1,b)==predicted,"same packed root changed the pending plan");
        history.observe(1,other); // contradict the old route
        history.interrupt();
        history.observe(1,a);
        check(!history.observe(1,b)[0],"contradicted route still predicts");
        history.interrupt();
        history.observe(2,a);
        check(!history.observe(2,b)[0],"prediction crossed installation identity");
    }
    // A prepared resource is the same resident payload, not a second cache.
    // Preparation cannot evict demand bytes, and demand still validates.
    {
        Cache prepared(3, 16);
        unsigned reads = 0, checks = 0;
        const auto validate = [&] { ++checks; };
        const auto read = [&](auto *out) { ++reads; std::fill_n(out, 8, 0x3d); };
        check(prepared.can_warm(0, 8), "cold member not eligible");
        auto early = prepared.acquire(0, 8, validate, read, true);
        check(early && !prepared.can_warm(0, 8), "warm did not retain the payload");
        check(!prepared.acquire(0, 8, validate, read, true), "warm repeated resident work");
        auto demand = prepared.acquire(0, 8, validate, read);
        check(early == demand && reads == 1 && checks == 3, "demand missed warm lease or skipped validation");
        prepared.acquire(1, 8, validate, read);
        check(!prepared.can_warm(2, 8) &&
              !prepared.acquire(2, 8, validate, read, true) &&
              prepared.stats().evictions == 0 && reads == 2,
              "speculation displaced demand data");
    }
    // A speculative load that began with spare capacity cannot evict a
    // real demand arriving before it completes.
    {
        Cache concurrent(2,8);
        std::promise<void> entered,release;
        auto gate=release.get_future();
        auto speculative=std::async(std::launch::async,[&]{
            return concurrent.acquire(0,8,[]{},[&](auto *out) {
                entered.set_value();gate.wait();std::fill_n(out,8,0x07);
            },true);
        });
        entered.get_future().get();
        auto required=concurrent.acquire(1,8,[]{},[](auto *out){std::fill_n(out,8,0x08);});
        release.set_value();
        check(speculative.get() && required && concurrent.stats().evictions==0 &&
              concurrent.resident_bytes()==8 && !concurrent.can_warm(0,8),
              "warm completion displaced concurrent demand");
        check(concurrent.acquire(1,8,[]{},[](auto *) {
            throw std::runtime_error("demand resource was evicted");
        })==required,"concurrent demand lost its resident lease");
    }
    Cache cache(5, 16);
    unsigned reads = 0, checks = 0;
    const auto validate = [&] { ++checks; };
    const auto read = [&](std::uint8_t *out) { ++reads; for (unsigned i = 0; i != 8; ++i) out[i] = i + reads; };
    auto first = cache.acquire(0, 8, validate, read);
    auto repeat = cache.acquire(0, 8, validate, read);
    check(first == repeat && reads == 1 && checks == 3, "reacquire reread or skipped validation");
    const auto warm=cache.stats();
    check(warm.requests==2 && warm.loads==1 && warm.hits==1 && warm.joined==0 &&
          warm.read_bytes==8 && warm.resident_bytes==8 && warm.budget==16,
          "archive statistics conflate validation, cache hits and physical loads");
    check((*first)[0] == 1 && (*first)[7] == 8, "wrong immutable payload");
    auto second = cache.acquire(1, 8, validate, read);
    cache.acquire(0, 8, validate, read); // member 1 is the least recently used
    cache.acquire(2, 8, validate, read);
    check(cache.resident_bytes() == 16 && (*second)[0] == 2, "eviction exceeded budget or invalidated a lease");
    cache.acquire(0, 8, validate, read);
    check(reads == 3, "recent member was evicted");
    cache.acquire(1, 8, validate, read);
    check(reads == 4, "evicted member was not reloaded");

    rejects([&] { cache.acquire(1, 8, [] { throw std::runtime_error("backing changed"); }, read); });
    check(cache.resident_bytes() == 8 && (*second)[0] == 2, "changed backing retained resident ownership");
    cache.acquire(1, 8, validate, read);
    check(reads == 5, "invalidated backing returned stale bytes");
    rejects([&] { cache.acquire(4, 8, validate, [](auto *) { throw std::runtime_error("short read"); }); });
    cache.acquire(4, 8, validate, read);
    check(reads == 6, "failed read poisoned later request");
    cache.acquire(3, 32, validate, [](auto *out) { std::fill_n(out, 32, 0x7f); });
    check(cache.resident_bytes() == 16, "oversize transient escaped residency budget");
    const auto mixed=cache.stats();
    check(mixed.validation_failures==1 && mixed.load_failures==1 &&
          mixed.evictions>0 && mixed.read_bytes==6*8+32 &&
          mixed.resident_bytes==16,"archive counters lost eviction, failure or transient reads");

    Cache changing(1, 8);
    bool unchanged = true;
    const auto validate_source = [&] { if (!unchanged) throw std::runtime_error("changed during read"); };
    rejects([&] {
        changing.acquire(0, 8, validate_source, [&](auto *out) {
            std::fill_n(out, 8, 0x11);
            unchanged = false;
        });
    });
    check(changing.resident_bytes() == 0, "first read published bytes before final source validation");
    check(changing.stats().read_bytes==8 && changing.stats().load_failures==1 &&
          changing.stats().validation_failures==0,"post-read validation failure reported as a successful load");
    unchanged = true;
    const auto admitted = changing.acquire(0, 8, validate_source, [](auto *out) { std::fill_n(out, 8, 0x22); });
    check((*admitted)[0] == 0x22, "failed first-read validation poisoned a later admission");

    Cache concurrent(2, 16);
    std::promise<void> entered, release, joined;
    auto gate = release.get_future().share();
    auto started = entered.get_future();
    auto joined_wait = joined.get_future();
    std::atomic<unsigned> physical_reads = 0;
    const auto blocked_read = [&](std::uint8_t *out) {
        ++physical_reads;
        entered.set_value();
        gate.wait();
        std::fill_n(out, 8, 0xa5);
    };
    auto load = std::async(std::launch::async, [&] { return concurrent.acquire(0, 8, [] {}, blocked_read); });
    started.get();
    rejects([&] { concurrent.acquire(0, 4, [] {}, [](auto *) {}); });
    auto join = std::async(std::launch::async, [&] {
        return concurrent.acquire(0, 8, [&] { joined.set_value(); }, blocked_read);
    });
    joined_wait.get();
    // A cold member can complete while another loader is blocked in storage.
    const auto unrelated = concurrent.acquire(1, 8, [] {}, [](auto *out) { std::fill_n(out, 8, 0x3c); });
    check((*unrelated)[0] == 0x3c, "unrelated load serialized behind storage");
    release.set_value();
    const auto a = load.get(), b = join.get();
    check(a == b && physical_reads == 1 && (*a)[7] == 0xa5, "concurrent requests did not share one complete payload");

    // A new mount owns a new cache, even when ordinals and sizes are identical.
    Cache remounted(5, 16);
    const auto fresh = remounted.acquire(0, 8, [] {}, [](auto *out) { std::fill_n(out, 8, 0x4d); });
    check(fresh != first && (*fresh)[0] == 0x4d && (*first)[0] == 1, "mount lifetime crossed resident owners");
    std::cout << "archive residency: reuse, validation, eviction, leases, failures, concurrent loading and remount PASS\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
