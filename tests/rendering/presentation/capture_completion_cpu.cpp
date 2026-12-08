#include "capture_completion.hpp"
#include "graphics_release_queue.hpp"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <latch>
#include <thread>
#include <vector>

namespace {
struct Receipt {
    std::atomic<bool> requested{},mapped{},busy{};
    unsigned maps{};
    bool cpu_ready() const {return mapped.load(std::memory_order_acquire);}
    bool completion_requested() const {return requested.load(std::memory_order_acquire);}
    bool readable() {
        if(cpu_ready())return true;
        requested.store(true,std::memory_order_release);
        return false;
    }
    bool publish_completed() {
        if(busy.load())return false;
        ++maps;
        mapped.store(true,std::memory_order_release);
        return true;
    }
};
}
void deferred_capture_destruction() {
    using ps2::renderer::gpu::GraphicsReleaseQueue;
    struct Allocation {
        std::atomic<unsigned> &destroyed;
        std::thread::id expected;
        Allocation(std::atomic<unsigned> &count,std::thread::id owner):destroyed(count),expected(owner) {}
        ~Allocation() {
            assert(expected==std::thread::id{} || std::this_thread::get_id()==expected);
            ++destroyed;
        }
    };
    const auto graphics=std::this_thread::get_id();
    GraphicsReleaseQueue queue;
    std::atomic<unsigned> destroyed{};
    std::vector<std::thread> readers;
    // Simulate EE and replay releasing their final references while the
    // graphics owner is stopped. Even the final release must return.
    for(unsigned reader=0;reader<4;++reader) {
        std::vector<std::shared_ptr<Allocation>> leases;
        for(unsigned i=0;i<256;++i)leases.push_back(queue.make<Allocation>(destroyed,graphics));
        readers.emplace_back([leases=std::move(leases)]() mutable {leases.clear();});
    }
    for(auto &reader:readers)reader.join();
    assert(destroyed==0);
    queue.drain();
    assert(destroyed==1024);
    // Device shutdown and late external owners cannot lose a release.
    std::vector<std::shared_ptr<Allocation>> late;
    for(unsigned i=0;i<128;++i)late.push_back(queue.make<Allocation>(destroyed,std::thread::id{}));
    std::thread reader([leases=std::move(late)]() mutable {leases.clear();});
    queue.close();
    reader.join();
    assert(destroyed==1152);
    queue.reopen();
    auto next=queue.make<Allocation>(destroyed,graphics);
    next.reset();
    assert(destroyed==1152);
    queue.drain();
    assert(destroyed==1153);
}

int main() {
    deferred_capture_destruction();
    using ps2::renderer::gpu::CaptureCompletionQueue;
    CaptureCompletionQueue<Receipt> queue;
    const auto first=std::make_shared<Receipt>(),second=std::make_shared<Receipt>(),gpu_only=std::make_shared<Receipt>();
    auto obsolete=std::make_shared<Receipt>();
    queue.track(1,first);queue.track(2,second);queue.track(3,gpu_only);queue.track(4,obsolete);
    obsolete.reset();
    unsigned queries{};
    auto completed=std::uint64_t{1};
    const auto observe=[&](std::uint64_t target){++queries;assert(target==2);return completed;};
    queue.service(observe);
    assert(!queries && queue.size()==3);
    // Suspend the owner before it has observed any device progress. Optional
    // EE readiness observations must still finish without a driver query.
    std::latch entered(1),resume(1);
    std::thread render([&] {
        entered.count_down();resume.wait();queue.service(observe);
    });
    entered.wait();
    for(unsigned i=0;i<4096;++i)assert(!first->readable() && !second->readable());
    assert(!queries && !first->maps && !second->maps);
    resume.count_down();render.join();
    assert(queries==1 && first->readable() && !second->readable() && !gpu_only->maps);
    assert(first->maps==1 && queue.size()==2);
    // A real CPU reader may be preparing the mapping. The optional service
    // neither waits on it nor incorrectly reports the receipt as readable.
    completed=2;second->busy=true;
    queue.service(observe);
    assert(queries==2 && !second->readable() && queue.size()==2);
    second->busy=false;queue.service(observe);
    assert(queries==3 && second->readable() && second->maps==1 && queue.size()==1);
    queue.service(observe);
    assert(queries==3 && !gpu_only->maps);
    queue.clear();assert(queue.size()==0);
    std::puts("Capture completion ownership PASS");
}
