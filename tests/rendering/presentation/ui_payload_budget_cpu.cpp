#include "render/ui_payload_budget.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

using Budget=ps2::renderer::queue::UiPayloadBudget;
using Credit=Budget::Credit;

int main() {
    Budget budget(100);
    auto unexpected=[](auto) { std::abort(); };
    Credit reused,other;
    budget.reserve(70,0,unexpected);
    reused.adopt(budget,70);
    budget.reserve(30,0,unexpected);
    other.adopt(budget,30);
    assert(budget.used()==100);

    // One publication reuses 70 bytes and adds 60. It must not deadlock
    // on its own shared lease; only the unrelated 30 bytes may block it.
    std::atomic<bool> waiting{},admitted{};
    std::thread producer([&] {
        budget.reserve(60,70,[&](auto wait) {
            waiting.store(true,std::memory_order_release);
            wait();
        });
        Credit fresh;
        fresh.adopt(budget,60);
        assert(budget.used()==130);
        admitted.store(true,std::memory_order_release);
    });
    while(!waiting.load(std::memory_order_acquire))std::this_thread::yield();
    assert(!admitted.load(std::memory_order_acquire));
    other=Credit{};
    producer.join();
    assert(admitted.load() && budget.used()==70);

    // A wholly oversized publication remains accurately charged, not
    // truncated to the nominal budget. Moving a lease releases only once.
    reused=Credit{};
    budget.reserve(180,0,unexpected);
    Credit large;
    large.adopt(budget,180);
    Credit moved(std::move(large));
    assert(!large.bytes() && moved.bytes()==180 && budget.used()==180);
    moved=Credit{};
    assert(budget.used()==0);

    // No waiting for a purely shared publication, or for bytes released
    // while no producer was waiting.
    budget.reserve(40,0,unexpected);
    Credit shared;
    shared.adopt(budget,40);
    budget.reserve(0,40,unexpected);
    assert(budget.used()==40);
    shared=Credit{};
    assert(budget.used()==0);
    std::puts("UI retained payload budget PASS");
}
