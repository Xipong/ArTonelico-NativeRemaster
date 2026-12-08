#include "ps2/memory.hpp"
#include <array>
#include <cassert>
#include <thread>

namespace ps2 { alignas(64) std::uint8_t g_ram[kRamSize]; }

struct Bytes final : ps2::DeviceRamBytes {
    explicit Bytes(std::string_view text):contents(text) {}
    std::string contents;
    std::atomic<bool> ready{};
    bool readable() const override {return ready.load();}
    void copy(std::size_t extent,std::size_t at,std::span<std::uint8_t> out) const override {
        assert(readable() && extent==contents.size());
        std::memcpy(out.data(),contents.data()+at,out.size());
    }
};

int main() {
    using namespace ps2;
    constexpr unsigned base=0x2000;
    std::memset(g_ram+base,'_',32);
    std::vector<unsigned> completions;
    auto publish=[&](unsigned at,std::string_view text,unsigned id) {
        auto source=std::make_shared<Bytes>(text);
        defer_ram_write(base+at,text.size(),[source,id,&completions](std::uint8_t *dst) {
            std::memcpy(dst,source->contents.data(),source->contents.size());
            completions.push_back(id);
        },source);
        return source;
    };
    auto left=publish(10,"abcde",1);
    auto right=publish(13,"XYZ",2);
    defer_ram_write(base+28,1,[&](std::uint8_t *dst){*dst='!';completions.push_back(3);});
    assert(!snapshot_deferred_ram_region(base+19,2));
    auto image=snapshot_deferred_ram_region(base+11,7);
    assert(image && !image->ready() && completions.empty());
    bool rejected=false;
    std::thread other([&] {
        try { (void)snapshot_deferred_ram_region(base,1); }
        catch(const std::logic_error &) { rejected=true; }
    });
    other.join();
    assert(rejected);
    left->ready=true;
    assert(!image->ready());
    right->ready=true;
    assert(image->ready() && completions.empty());
    // Mutating a byte outside the overlapping writes changes only live RAM.
    store_ram(base+17,std::uint8_t{'*'});
    assert(completions.empty());
    store_ram(base+14,std::uint8_t{'?'});
    assert((completions==std::vector<unsigned>{1,2}));
    std::weak_ptr<Bytes> held=right;
    left.reset();right.reset();
    assert(!held.expired());
    std::thread recorder([&] {
        const auto bytes=image->resolve();
        assert((std::string_view(reinterpret_cast<const char *>(bytes.data()),bytes.size())=="bcXYZ__"));
        assert(image->ready() && image->resolve().data()==bytes.data());
    });
    recorder.join();
    assert(held.expired() && (completions==std::vector<unsigned>{1,2}));
    // One legacy observer in the requested region joins the exact FIFO
    // prefix. A subsequent unrelated write stays pending.
    auto projected=publish(27,"123",4);
    defer_ram_write(base,1,[&](std::uint8_t *){completions.push_back(5);});
    assert(!snapshot_deferred_ram_region(base+28,1));
    assert(g_ram[base+28]=='2' && (completions==std::vector<unsigned>{1,2,3,4}));
    ram_observe_all();
    assert(completions.back()==5);
    // A saturated writer revising a single byte cannot make this one-byte
    // observation retain an unbounded chain of older device versions.
    std::vector<std::weak_ptr<Bytes>> old;
    for(unsigned i=0;i!=256;++i)old.emplace_back(publish(3,"x",6));
    auto latest=publish(3,"z",7);
    latest->ready=true;
    auto byte=snapshot_deferred_ram_region(base+3,1);
    assert(byte && byte->ready());
    ram_observe_all();
    assert(std::all_of(old.begin(),old.end(),[](const auto &source){return source.expired();}));
    assert(byte->resolve()[0]=='z');
    assert(!snapshot_deferred_ram_region(kRamSize,0));
    try { (void)snapshot_deferred_ram_region(kRamSize-1,SIZE_MAX); assert(false); }
    catch(const std::out_of_range &) {}
}
