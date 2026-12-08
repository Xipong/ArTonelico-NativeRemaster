#include "async_raster_spool.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <latch>
#include <thread>

using Spool=ps2::AsyncRasterSpool;
using Pixels=std::vector<std::uint32_t>;

namespace {
template<class Ready> void until(Ready ready) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(!ready()) {
        if(std::chrono::steady_clock::now()>=deadline)
            throw std::runtime_error("storage owner did not reach expected state");
        std::this_thread::yield();
    }
}
void stopped_storage_owner() {
    std::latch entered(1),resume(1);
    Spool spool(128,96);
    Pixels reserved(1,78);
    reserved.reserve(32);
    auto resident=spool.capture(reserved);
    assert(!resident.deferred() && spool.resident_bytes()==128 && reserved.front()==78);
    Pixels in_flight(8,77);
    auto first=spool.capture(in_flight,[&](std::size_t,auto write) {
        entered.count_down();resume.wait();write();
    });
    entered.wait();
    std::vector<Spool::Snapshot> edits;
    for(unsigned revision=1;revision<=512;++revision) {
        Pixels pixels(8,revision);
        pixels.back()=revision+1;
        edits.push_back(spool.capture(pixels));
        assert(edits.back().deferred() && !pixels.capacity());
    }
    assert(spool.written_bytes()==0 && spool.pending_bytes()==513*32);
    assert(spool.peak_pending_bytes()==513*32 && spool.resident_bytes()==128);
    std::thread consumer([&] {
        Pixels original;
        first.restore(original,[](std::size_t,const auto &) {
            assert(false && "pending raster must not emit a disk-read event");
        }); // first worker owns an independent read lease
        assert(original==Pixels(8,77) && !first.deferred());
        // Consume pending jobs before the suspended writer can observe them.
        for(unsigned revision=512;revision;--revision) {
            Pixels restored;
            edits.back().restore(restored);
            assert(restored.size()==8 && restored.front()==revision && restored.back()==revision+1);
            edits.pop_back();
        }
        resident={};
    });
    consumer.join();
    assert(spool.pending_bytes()==32 && spool.resident_bytes()==0);
    resume.count_down();
    until([&]{return spool.pending_bytes()==0;});
    assert(spool.written_bytes()==32);
}
void committed_segments() {
    Spool spool(128,96);
    Pixels reserved(32,78);
    auto resident=spool.capture(reserved);
    std::vector<Spool::Snapshot> edits;
    for(unsigned revision=1;revision<=512;++revision) {
        Pixels pixels(8,revision);pixels.back()=revision+1;
        edits.push_back(spool.capture(pixels));
    }
    until([&]{return spool.pending_bytes()==0;});
    assert(spool.written_bytes()==512*32 && spool.resident_bytes()==128);
    std::size_t read_count=0,read_bytes=0;
    for(unsigned revision=512;revision;--revision) {
        Pixels restored;
        edits.back().restore(restored,[&](std::size_t bytes,const auto &read) {
            ++read_count;read_bytes+=bytes;
            read();
        });
        assert(restored.size()==8 && restored.front()==revision && restored.back()==revision+1);
        edits.pop_back();
    }
    assert(read_count==512 && read_bytes==512*32);
    resident={};
    Pixels fresh(32,3);
    auto new_resident=spool.capture(fresh);
    assert(!new_resident.deferred() && fresh.size()==32 && spool.resident_bytes()==128);
}
void stale_and_failed_storage() {
    std::latch entered(1),resume(1);
    Spool spool(1,96);
    Pixels first(8,8),stale(8,9),bad(8,10);
    auto hold=spool.capture(first,[&](std::size_t,auto write){entered.count_down();resume.wait();write();});
    entered.wait();
    auto obsolete=spool.capture(stale,[](std::size_t,auto){throw std::runtime_error("obsolete raster wrote to disk");});
    obsolete={};
    auto failed=spool.capture(bad,[](std::size_t,auto){throw std::runtime_error("injected disk error");});
    resume.count_down();
    until([&]{return spool.failed_writes()!=0;});
    assert(spool.failed_writes()==1 && spool.pending_bytes()==32);
    Pixels restore;
    hold.restore(restore);
    assert(restore==Pixels(8,8));
    bool error=false;
    try {failed.restore(restore);}catch(const std::runtime_error &e){error=std::string(e.what())=="injected disk error";}
    assert(error && spool.pending_bytes()==0);
    Pixels later(8,11);
    error=false;
    try {spool.capture(later);}catch(const std::runtime_error &){error=true;}
    assert(error && later==Pixels(8,11));
}
}
int main() {
    stopped_storage_owner();committed_segments();stale_and_failed_storage();
    std::puts("UI asynchronous raster spool PASS");
}
