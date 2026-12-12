// The native graphics message ring (runtime/src/render/queue.cpp) under two threads, no game needed: ninja ps2queuestresstest
//
// A producer posts numbered messages of random sizes into a small ring (so it wraps and fills all the time), sometimes in held
// batches, sometimes pausing so the consumer goes to sleep; a consumer checks every message (number, type, size, every payload
// byte), sometimes slowly so the producer waits for space. A third thread calls wake() now and then. Fails on any wrong message and
// on a lost wake-up: the producer never pauses for more than 2 ms, so a consumer sleep (2 s limit) of over 100 ms means the producer
// published without waking it (the third thread's wake() every 250 ms only shortens such a sleep).
#include "render/queue.hpp"
#include "ps2/at1_tail_trace.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <thread>

using namespace ps2::renderer::queue;

namespace {
thread_local std::size_t *count_allocations{};
}
void *operator new(std::size_t size) {
    if(count_allocations)++*count_allocations;
    if(auto *p=std::malloc(size ? size : 1))return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size) {return ::operator new(size);}
[[gnu::noinline]] void operator delete(void *p) noexcept {std::free(p);}
void operator delete[](void *p) noexcept {::operator delete(p);}
void operator delete(void *p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void *p,std::size_t) noexcept {::operator delete(p);}

namespace {

std::uint8_t pattern(std::uint32_t n, std::uint32_t i) { return static_cast<std::uint8_t>(n * 131u + i * 7u + (i >> 8)); }

int run(std::size_t capacity, std::uint32_t messages, std::uint32_t seed) {
    Ring ring;
    ring.start(capacity);
    std::atomic<bool> done{false};
    std::atomic<std::uint32_t> errors{0};
    std::atomic<std::uint64_t> lost{0}, sleeps{0};

    std::thread consumer([&] {
        std::mt19937 rng(seed * 7 + 1);
        std::uint32_t expect = 0;
        bool expect_seal = true, expect_clock = true;
        while (expect < messages) {
            Header h;
            const auto wake = ring.wake_ticket();
            if (!ring.peek(h)) {
                const auto t0 = std::chrono::steady_clock::now();
                ring.wait_for_work(2000,wake);
                sleeps.fetch_add(1);
                if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(100) && lost.fetch_add(1) == 3) {
                    std::printf("FAIL: the consumer slept over 100 ms with work posted 4 times (lost wake-ups), at message %u\n", expect);
                    std::fflush(stdout);
                    std::_Exit(1);
                }
                continue;
            }
            // Each clock and picture belongs to the exact preceding work
            // prefix, including when either thread has lapped the storage.
            if (expect % 137 == 0 && expect_seal) {
                if (h.type != kPresent || h.arg0 != expect || !ring.front_picture()) std::abort();
                ring.pop();
                expect_seal = false;
                continue;
            }
            if (expect % 137 == 0 && expect_clock) {
                if (h.type != kVblank || h.arg0 != expect) std::abort();
                ring.pop();
                expect_clock = false;
                continue;
            }
            expect_clock = expect_seal = true;
            const auto n=h.arg0;
            const auto *small=ring.front_operand_if<std::array<std::uint8_t,16>>();
            const auto *large=ring.front_operand_if<std::array<std::uint8_t,96>>();
            bool ok = n==expect && h.type==kWorldScene+n%3 && h.arg1==(n^0x5A5A5A5Au) &&
                      bool(small)==(n%3==1) && bool(large)==(n%3==2);
            if (small) for (unsigned i=0;i<small->size();++i) ok &= (*small)[i]==pattern(n,i);
            if (large) for (unsigned i=0;i<large->size();++i) ok &= (*large)[i]==pattern(n,i);
            if (!ok && errors.fetch_add(1)<5) std::fprintf(stderr,"wrong message: expected %u, got %u (type %u)\n",expect,n,h.type);
            ring.pop();
            ++expect;
            if (rng() % 4096 == 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 3000));   // let the ring fill up
        }
        done.store(true);
    });

    std::thread waker([&] {
        while (!done.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            ring.wake();
        }
    });

    std::mt19937 rng(seed);
    std::array<std::uint8_t, 16> ticket;
    std::array<std::uint8_t, 96> picture;
    for (std::uint32_t n = 0; n < messages; ++n) {
        if (n % 137 == 0) {
            ring.seal(std::make_unique<Ring::Picture>(n, 0));
            ring.publish_vblank(n);
        }
        if (rng() % 64 == 0) ring.hold();
        const auto type = static_cast<Type>(kWorldScene + n % 3);
        const auto stamp = n ^ 0x5A5A5A5Au;
        auto send = [&](auto &payload) {
            for (unsigned i = 0; i < payload.size(); ++i) payload[i] = pattern(n, i);
            ring.prepare_operand<std::decay_t<decltype(payload)>>()=payload;
            ring.post({type, n, stamp});
        };
        switch (n % 3) {
        case 0: ring.post({type, n, stamp}); break;
        case 1: send(ticket); break;
        case 2: send(picture); break;
        }
        if (rng() % 16 == 0) ring.flush();
        if (rng() % 1024 == 0) {
            ring.flush();
            std::this_thread::sleep_for(std::chrono::microseconds(rng() % 200));   // let the consumer go to sleep
        }
    }
    ring.flush();
    consumer.join();
    waker.join();
    std::printf("ring %zu slots, %u messages: %u wrong, %llu consumer sleeps, %llu lost wake-ups\n", capacity, messages, errors.load(),
                static_cast<unsigned long long>(sleeps.load()), static_cast<unsigned long long>(lost.load()));
    return errors.load() || lost.load() ? 1 : 0;
}

// Source publication must finish while the graphics owner is completely
// stopped at a full work FIFO. Both exact requested images belong to the
// same work prefix, with a distinct observable clock before each.
void check_source_frontier() {
    Ring ring;
    ring.start(2);
    ring.post({kWorldScene,1,0});
    ring.post({kWorldScene,2,0});
    std::atomic<bool> published{};
    std::thread ee([&] {
        for (auto frame : {1927u,1928u}) {
            ring.publish_vblank(frame);
            ring.seal(std::make_unique<Ring::Picture>(frame,frame+1));
        }
        published.store(true,std::memory_order_release);
    });
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while (!published.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now()>=deadline) std::abort();
        std::this_thread::yield();
    }
    ee.join();
    Header h;
    if (ring.pending_pictures()!=2) std::abort();
    for (auto value : {1u,2u}) {
        if (!ring.peek(h) || h.type!=kWorldScene || h.arg0!=value) std::abort();
        ring.pop();
        if (ring.pending_pictures()!=2) std::abort();
    }
    for (auto frame : {1927u,1928u}) {
        if (!ring.peek(h) || h.type!=kVblank || h.arg0!=frame || ring.vblank_intervals()!=1) std::abort();
        ring.pop();
        if (!ring.peek(h) || h.type!=kPresent || h.arg0!=frame) std::abort();
        auto *receipt=ring.front_picture();
        if (!ring.peek(h) || ring.front_picture()!=receipt || receipt->header.arg1!=frame+1) std::abort();
        if (ring.pending_pictures()!=1929u-frame) std::abort();
        ring.pop();
    }
    if (ring.pending_pictures()!=0 || !ring.empty() || ring.peek(h)) std::abort();

    // Exact captures can accumulate without a single draw. Check concurrent
    // publication, retirement, and page rollover on the source cursor.
    std::thread source([&] {
        for (unsigned n=0;n<10000;++n) ring.seal(std::make_unique<Ring::Picture>(n,n+1));
    });
    for (unsigned n=0;n<10000;++n) {
        for (;;) {
            const auto wake = ring.wake_ticket();
            if (ring.peek(h)) break;
            ring.wait_for_work(100,wake);
        }
        if (h.type!=kPresent || h.arg0!=n || ring.front_picture()->header.arg1!=n+1 ||
            ring.pending_pictures()==0) std::abort();
        ring.pop();
    }
    source.join();
    if (ring.pending_pictures()!=0 || !ring.empty()) std::abort();
}

// The required author must finish an arbitrarily larger finite prefix
// than the former ring, with no renderer running. Verify command, operand,
// clock and exact source ordering on every page, including a held marker.
void check_elastic_frontier() {
    struct Operand {
        std::unique_ptr<unsigned> value;
    };
    Ring ring;
    ring.start(4,true);
    constexpr unsigned count=4097;
    std::atomic<bool> published{};
    std::thread ee([&] {
        for (unsigned n=0;n<count;++n) {
            ring.hold();
            auto &operand=ring.prepare_operand<Operand>();
            const auto receipt=ring.defer_post({kScreenPrimitive,n,n+1});
            if(!receipt || !ring.can_extend(receipt)) std::abort();
            operand.value=std::make_unique<unsigned>(n^0xdeadbeefu);
            if(&ring.deferred_operand<Operand>(receipt)!=&operand) std::abort();
            ring.finish_deferred(receipt);
            ring.publish_vblank(n);
            ring.seal(std::make_unique<Ring::Picture>(n,n+2));
        }
        // Optional try_post keeps the original admission contract.
        if(ring.try_post({kNativeDialogue,0,0})) std::abort();
        ring.flush();
        published.store(true,std::memory_order_release);
    });
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!published.load(std::memory_order_acquire)) {
        if(std::chrono::steady_clock::now()>=deadline) std::abort();
        std::this_thread::yield();
    }
    ee.join();
    Header h;
    for(unsigned n=0;n<count;++n) {
        if(!ring.peek(h) || h.type!=kScreenPrimitive || h.arg0!=n || h.arg1!=n+1)
            std::abort();
        auto &operand=ring.front_operand<Operand>();
        if(!operand.value || *operand.value!=(n^0xdeadbeefu))std::abort();
        if(!ring.peek(h) || &ring.front_operand<Operand>()!=&operand)std::abort();
        operand.value.reset();
        ring.pop();
        if(!ring.peek(h) || h.type!=kVblank || h.arg0!=n || ring.vblank_intervals()!=1)
            std::abort();
        ring.pop();
        if(!ring.peek(h) || h.type!=kPresent || h.arg0!=n ||
           !ring.front_picture() || ring.front_picture()->header.arg1!=n+2)std::abort();
        ring.pop();
    }
    if(!ring.empty() || ring.peek(h))std::abort();
    // Admission reopens after retirement, without reusing an old page index.
    if(!ring.try_post({kNativeDialogue,1,2}) ||
       !ring.peek(h) || h.type!=kNativeDialogue || h.arg0!=1)std::abort();
    ring.pop();
    if(!ring.empty())std::abort();

    // A picture-only burst must also finish before any consumer runs.
    for(unsigned n=0;n<count;++n)ring.seal(std::make_unique<Ring::Picture>(n,n+3));
    for(unsigned n=0;n<count;++n) {
        if(!ring.peek(h) || h.type!=kPresent || h.arg0!=n || h.arg1!=n+3)std::abort();
        ring.pop();
    }
    if(!ring.empty())std::abort();
}

// Preparing an operand across a page boundary does not consume/admit a
// command. A refused optional post must leave the preceding marker editable.
void check_refused_prepared_operand() {
    struct Operand { unsigned value{}; };
    Ring ring;
    ring.start(1,true);
    ring.hold();
    ring.prepare_operand<Operand>().value=41;
    const auto first=ring.defer_post({kScreenPrimitive,1,0});
    auto &next=ring.prepare_operand<Operand>();
    next.value=42;
    if(ring.try_post({kScreenPrimitive,2,0}) || !ring.can_extend(first))std::abort();
    if(ring.deferred_operand<Operand>(first).value!=41 ||
       !ring.replace_deferred_operand(first,{kScreenPrimitive,1,11},Operand{41}))std::abort();
    const auto second=ring.defer_post({kScreenPrimitive,2,22});
    if(&ring.deferred_operand<Operand>(second)!=&next)std::abort();
    ring.flush();

    Header h;
    for(unsigned n=1;n<=2;++n) {
        if(!ring.peek(h) || h.type!=kScreenPrimitive || h.arg0!=n ||
           h.arg1!=11*n || ring.front_operand<Operand>().value!=40+n)std::abort();
        ring.pop();
    }
    // A following page can be prepared without invalidating the open batch.
    ring.prepare_operand<ImageRetirements>()={{0},1};
    const auto retire=ring.defer_post({kImageRetire,0,0});
    ring.prepare_operand<Operand>().value=55;
    auto &batch=ring.deferred_operand<ImageRetirements>(retire);
    for(unsigned i=1;i<12;++i)if(!batch.append(i))std::abort();
    if(batch.append(12))std::abort();
    ring.post({kScreenPrimitive,3,0});
    ring.flush();
    if(!ring.peek(h) || h.type!=kImageRetire)std::abort();
    const auto &received=ring.front_operand<ImageRetirements>();
    if(received.count!=12)std::abort();
    for(unsigned i=0;i<received.count;++i)if(received.objects[i]!=i)std::abort();
    ring.pop();
    if(!ring.peek(h) || h.arg0!=3 || ring.front_operand<Operand>().value!=55)std::abort();
    ring.pop();
    if(!ring.empty())std::abort();
}

// A short stream whose consumer keeps up should not keep allocating
// transport storage. Construction of the actual source is outside the probe.
void check_steady_transport() {
    struct OwnedPicture final : Ring::Picture {
        std::shared_ptr<unsigned> owner;
        OwnedPicture(unsigned frame,std::shared_ptr<unsigned> value)
            :Picture(frame,0),owner(std::move(value)) {}
    };
    struct Lease { std::shared_ptr<unsigned> owner; std::array<std::uint8_t,96> bytes; };
    Ring ring;
    ring.start(128,true);
    auto owner=std::make_shared<unsigned>();
    std::array<std::uint8_t,96> bytes{};
    std::size_t allocations{};
    for(unsigned frame=0;frame<4352;++frame) {
        auto picture=std::make_unique<OwnedPicture>(frame,owner);
        if(frame>=256)count_allocations=&allocations;
        ring.hold();
        for(unsigned n=0;n<16;++n) {
            bytes.back()=pattern(frame,n);
            ring.prepare_operand<Lease>()={owner,bytes};
            ring.post({kWorldScene,frame,n});
        }
        ring.seal(std::move(picture));
        Header header;
        for(unsigned n=0;n<16;++n) {
            if(!ring.peek(header) || header.type!=kWorldScene ||
               header.arg0!=frame || header.arg1!=n ||
               ring.front_operand<Lease>().bytes.back()!=pattern(frame,n) || ring.front_operand<Lease>().owner!=owner)
                std::abort();
            ring.pop();
        }
        if(!ring.peek(header) || header.type!=kPresent || header.arg0!=frame ||
           owner.use_count()!=2)std::abort();
        ring.pop();
        if(owner.use_count()!=1 || !ring.empty())std::abort();
        count_allocations=nullptr;
    }
    std::printf("steady transport: 65536 commands and 4096 seals, %zu allocations after warmup\n",allocations);
    if(allocations)std::abort();
}

void check_sparse_operand_lifetimes() {
    struct Operand {
        std::shared_ptr<unsigned> value;
    };
    Ring ring;
    ring.start(4096,true);
    constexpr unsigned count=4097;
    // The consumer races with the producer constructing other operands on
    // the same page. Scalar commands never read an operand.
    const auto typed=[](unsigned n){return n%131==0 || n%131==25;};
    std::thread consumer([&] {
        Header header;
        for(unsigned n=0;n<count;++n) {
            const auto wake=ring.wake_ticket();
            if(!ring.peek(header))ring.wait_for_work(1,wake);
            while(!ring.peek(header))std::this_thread::yield();
            if(header.arg0!=n || header.type!=(typed(n)?kScreenPrimitive:kState))std::abort();
            std::weak_ptr<unsigned> lifetime;
            if(typed(n)) {
                auto &operand=ring.front_operand<Operand>();
                if(!operand.value || *operand.value!=n)std::abort();
                lifetime=operand.value;
                if(!ring.peek(header) || lifetime.expired())std::abort();
            }
            ring.pop();
            if(!lifetime.expired())std::abort();
        }
    });
    for(unsigned n=0;n<count;++n) {
        if(typed(n)) {
            auto &operand=ring.prepare_operand<Operand>();
            const auto receipt=ring.defer_post({kScreenPrimitive,n,0});
            if(&operand!=&ring.deferred_operand<Operand>(receipt))std::abort();
            operand.value=std::make_shared<unsigned>(n);
            ring.finish_deferred(receipt);
        } else ring.post({kState,n,0});
    }
    consumer.join();
    if(!ring.empty())std::abort();
}

void check_mixed_operand_types() {
    using Small=std::unique_ptr<unsigned>;
    struct Large {
        std::array<std::uint8_t,1024> bytes{};
        std::shared_ptr<unsigned> lifetime;
    };

    // The first page is full and the next reservation is refused. Changing
    // its type releases that private operand, not the preceding marker.
    {
        Ring ring;
        ring.start(1,true);
        const auto marker=ring.try_hold_owned({kAuthoredScene,0,0});
        if(!marker.sequence)std::abort();
        auto &abandoned=ring.prepare_operand<Large>();
        abandoned.lifetime=std::make_shared<unsigned>(7);
        std::weak_ptr<unsigned> lifetime=abandoned.lifetime;
        if(ring.try_post({kWorldScene,1,0}))std::abort();
        auto &small=ring.prepare_operand<Small>();
        if(!lifetime.expired())std::abort();
        small=std::make_unique<unsigned>(11);
        const auto receipt=ring.defer_post({kWorldScene,1,0});
        if(&ring.deferred_operand<Small>(receipt)!=&small)std::abort();
        ring.prepare_operand<Large>().lifetime=std::make_shared<unsigned>(12);
        const auto second=ring.defer_post({kWorldScene,2,1});
        if(!second)std::abort();
        unsigned visited{};
        if(!ring.all_after_operands(marker,[&](const Header &header,const Ring::Operand &operand) {
            ++visited;
            if(header.arg0==1) {
                const auto *value=operand.get<Small>();
                return value && *value && **value==11 && !operand.get<Large>();
            }
            const auto *value=operand.get<Large>();
            return header.arg0==2 && value && value->lifetime && *value->lifetime==12 && !operand.get<Small>();
        }) || visited!=2)std::abort();
        ring.flush();
        Header header;
        if(!ring.peek(header) || header.type!=kAuthoredScene)std::abort();
        ring.pop();
        if(!ring.peek(header) || ring.front_operand_if<Large>() ||
           *ring.front_operand<Small>()!=11)std::abort();
        ring.pop();
        if(!ring.peek(header) || ring.front_operand_if<Small>() ||
           *ring.front_operand<Large>().lifetime!=12)std::abort();
        ring.pop();
        if(!ring.empty())std::abort();
    }

    // Mixed pools on the same page: no type confusion when the consumer
    // retires cells while the producer grows a different pool.
    for(const bool concurrent:{false,true}) {
        Ring ring;ring.start(128,true);
        constexpr unsigned count=32769;
        const auto produce=[&] {
            for(unsigned n=0;n<count;++n) {
                if(n%5==1) {ring.post({kScreenPrimitive,n,0});continue;}
                if(n%5==0) {
                    auto &large=ring.prepare_operand<Large>();
                    large.lifetime=std::make_shared<unsigned>(n);
                    large.bytes.back()=static_cast<std::uint8_t>(n);
                } else {
                    ring.prepare_operand<Small>()=std::make_unique<unsigned>(n);
                }
                const auto receipt=ring.defer_post({kWorldScene,n,0});
                ring.finish_deferred(receipt);
            }
            ring.flush();
        };
        const auto consume=[&] {
            Header header;
            for(unsigned n=0;n<count;++n) {
                while(!ring.peek(header))std::this_thread::yield();
                if(header.arg0!=n)std::abort();
                std::weak_ptr<unsigned> lifetime;
                if(n%5==0) {
                    auto &large=ring.front_operand<Large>();
                    if(ring.front_operand_if<Small>() || !large.lifetime ||
                       *large.lifetime!=n || large.bytes.back()!=static_cast<std::uint8_t>(n))std::abort();
                    lifetime=large.lifetime;
                } else if(n%5!=1) {
                    if(ring.front_operand_if<Large>() || *ring.front_operand<Small>()!=n)std::abort();
                } else if(header.type!=kScreenPrimitive || ring.front_operand_if<Large>() ||
                          ring.front_operand_if<Small>())std::abort();
                ring.pop();
                if(!lifetime.expired())std::abort();
            }
        };
        if(concurrent) {std::thread reader(consume);produce();reader.join();}
        else {produce();consume();}
        if(!ring.empty())std::abort();
    }
}

void check_retyped_operands() {
    struct Small {std::shared_ptr<unsigned> lifetime;};
    struct Large {
        std::array<std::uint8_t,1024> bytes{};
        std::shared_ptr<unsigned> lifetime;
    };
    for(const auto capacity:{1u,4u,128u})for(const bool concurrent:{false,true}) {
        Ring ring;ring.start(capacity,true);
        constexpr unsigned count=4097;
        const auto produce=[&] {
            for(unsigned n=0;n<count;++n) {
                ring.hold();
                auto &initial=ring.prepare_operand<Small>();
                initial.lifetime=std::make_shared<unsigned>(n);
                std::weak_ptr<unsigned> original=initial.lifetime;
                const auto receipt=ring.defer_post({kScreenPrimitive,n,0});
                // Reserve the next slot (possibly a different private page)
                // before changing the current marker's operand type.
                auto &next=ring.prepare_operand<Small>();
                next.lifetime=std::make_shared<unsigned>(n+1);
                std::weak_ptr<unsigned> abandoned=next.lifetime;
                Large large;large.bytes.back()=static_cast<std::uint8_t>(n);
                large.lifetime=std::make_shared<unsigned>(n+2);
                std::weak_ptr<unsigned> prior=large.lifetime;
                if(!ring.replace_deferred_operand(receipt,{kWorldScene,n,1},std::move(large)) ||
                   !abandoned.expired() || !original.expired())std::abort();
                // Repeated same-slot retypes must reuse the canceled pool
                // cell rather than consume another command or exhaust it.
                Small small{std::make_shared<unsigned>(n+3)};
                if(!ring.replace_deferred_operand(receipt,{kScreenPrimitive,n,2},std::move(small)) ||
                   !prior.expired())std::abort();
                Small same{std::make_shared<unsigned>(n+4)};
                if(!ring.replace_deferred_operand(receipt,{kScreenPrimitive,n,3},std::move(same)))std::abort();
                ring.flush();
                if(ring.replace_deferred_operand(receipt,{kWorldScene,n,0},Large{}))std::abort();
            }
        };
        const auto consume=[&] {
            Header header;
            for(unsigned n=0;n<count;++n) {
                while(!ring.peek(header))std::this_thread::yield();
                if(header.type!=kScreenPrimitive || header.arg0!=n || header.arg1!=3 ||
                   ring.front_operand_if<Large>())std::abort();
                auto &value=ring.front_operand<Small>();
                if(!value.lifetime || *value.lifetime!=n+4)std::abort();
                std::weak_ptr<unsigned> lifetime=value.lifetime;
                ring.pop();
                if(!lifetime.expired())std::abort();
            }
        };
        if(concurrent) {std::thread reader(consume);produce();reader.join();}
        else {produce();consume();}
        if(!ring.empty() || ring.producer_position()!=count)std::abort();
    }
}

void check_live_scene_selection() {
    struct Bank final:Ring::Revision {
        unsigned value{};
        void release_visuals() override {
            value=0;
            if(ordinal%31==0)std::this_thread::yield();
        }
    };
    constexpr unsigned count=20000;
    Ring ring;
    ring.start(8,true);
    ring.use_live_scene();
    std::atomic<bool> pinned{};
    std::thread writer([&] {
        for(unsigned n=1;n<=count;++n) {
            auto revision=std::make_shared<Bank>();
            revision->value=n;
            ring.write_scene(1,n%2,revision);
            ring.prepare_operand<std::shared_ptr<Bank>>()=std::move(revision);
            ring.post({kWorldScene,n,0});
            ring.seal(std::make_unique<Ring::Picture>(n,0));
            if(n==16)while(!pinned.load(std::memory_order_acquire))std::this_thread::yield();
            if(n%97==0)std::this_thread::yield();
        }
    });
    unsigned retired=0,live=0;
    while(ring.consumed_pictures()<count) {
        if(!pinned && ring.pending_pictures()<16) {std::this_thread::yield();continue;}
        const auto through=ring.pin_latest();
        pinned.store(true,std::memory_order_release);
        while(ring.consumed_pictures()<through) {
            Header h;
            if(!ring.peek(h))std::abort();
            if(h.type==kWorldScene) {
                auto &bank=*ring.front_operand<std::shared_ptr<Bank>>();
                const auto phase=bank.acquire();
                if(phase==Ring::Revision::retiring) {std::this_thread::yield();continue;}
                if(phase==Ring::Revision::compact) {
                    if(bank.value || h.arg0+2>through || bank.replaced_at.load()!=h.arg0+2)std::abort();
                    ++retired;
                } else {
                    if(bank.value!=h.arg0)std::abort();
                    if(h.arg0==through) {
                        // A selected source can retry while the producer wraps
                        // both pages. Popping it must leave the writer intact.
                        const auto work=ring.consumed_work();
                        ring.select_before_writer(h,through,[&](const Ring::Picture &p,std::uint64_t end) {
                            return p.header.arg0==through && end==work+1;
                        });
                        if(h.type!=kPresent || h.arg0!=through)std::abort();
                        std::this_thread::yield();
                        if(!ring.peek(h) || h.type!=kPresent || h.arg0!=through)std::abort();
                        ring.pop();
                        if(!ring.peek(h) || h.type!=kWorldScene || h.arg0!=through ||
                           ring.consumed_work()!=work || &bank!=ring.front_operand<std::shared_ptr<Bank>>().get() ||
                           bank.value!=through)std::abort();
                    }
                    ++live;
                }
            } else if(h.type!=kPresent || h.arg0!=ring.consumed_pictures()+1)std::abort();
            ring.pop();
        }
    }
    writer.join();
    if(live+retired!=count || live<2 || retired<14 || !ring.empty())std::abort();
    std::printf("live selection: %u pinned, %u retired\n",live,retired);
}

int check_pressure_journal() {
    if (!ps2::tail_trace::defer_slow_steps()) return 0;
    auto &ring=render();
    ring.start(32);
    ring.hold();
    while (ring.try_post({kWorldScene,0,0})) {}
    std::thread consumer([&] {
        Header h;
        // The batch cannot be seen until waiting for space forces publication.
        for (;;) {
            const auto wake = ring.wake_ticket();
            if (ring.peek(h)) break;
            ring.wait_for_work(1000,wake);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        ring.pop();
    });
    ring.post({kWorldScene,0,0});
    consumer.join();
    ring.flush();
    auto *file=std::tmpfile();
    if (!file) return 1;
    ps2::tail_trace::slow_journal().finish(file);
    std::rewind(file);
    char line[256]{};
    bool found=false;
    while (std::fgets(line,sizeof line,file))
        found |= std::strstr(line,"phase=producer-backpressure route=ee-to-render frame=0")!=nullptr;
    std::fclose(file);
    return found?0:1;
}

}  // namespace

int main() {
    check_live_scene_selection();
    check_source_frontier();
    check_elastic_frontier();
    check_refused_prepared_operand();
    check_steady_transport();
    check_sparse_operand_lifetimes();
    check_mixed_operand_types();
    check_retyped_operands();
    int failed = check_pressure_journal();
    failed |= run(64, 2000000, 1);
    failed |= run(256, 2000000, 2);
    failed |= run(4096, 1000000, 3);
    std::printf(failed ? "FAIL\n" : "PASS\n");
    return failed;
}
