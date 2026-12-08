#include "ps2/memory.hpp"
#include <array>
#include <cassert>
#include <thread>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
std::uint8_t slow_ld8(std::uint32_t) {throw std::logic_error("read outside RAM");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::logic_error("read outside RAM");}
}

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
    // A stopped device can be overwritten without copying it. Keep exactly
    // the live revisions even before a consumer has processed one command.
    std::vector<std::weak_ptr<Bytes>> obsolete;
    for(unsigned i=0;i!=1024;++i) {
        auto source=std::make_shared<Bytes>("abcdef");
        publish_device_ram(base,6,source);
        obsolete.push_back(source);
    }
    assert(std::all_of(obsolete.begin(),obsolete.end()-1,[](const auto &ref){return ref.expired();}));
    auto original=obsolete.back().lock();
    auto center=std::make_shared<Bytes>("1234");
    publish_device_ram(base+1,4,center);
    fill_ram(base+2,'!',2);
    auto retained=snapshot_deferred_ram_region(base,6);
    assert(retained && !retained->ready() && ld8(base+2)=='!');
    center->ready=true;
    assert(ld8(base+4)=='4'); // No earlier receipt needs to be ready.
    assert(!original->readable());
    fill_ram(base,'x',6);
    assert(!deferred_ram::pending.load() && ld32(base)==0x78787878);
    original->ready=true;
    auto saved=retained->resolve();
    assert(std::string_view(reinterpret_cast<const char *>(saved.data()),saved.size())=="a1!!4f");

    auto busy=std::make_shared<Bytes>("waiting");
    publish_device_ram(base,7,busy);
    try {replace_ram_image([](auto *,auto){throw std::runtime_error("truncated");});assert(false);}
    catch(const std::runtime_error &) {}
    assert(deferred_ram::pending.load() && !busy->readable());
    replace_ram_image([](auto *ram,auto size){std::memset(ram,'S',size);});
    assert(ld8(base)=='S' && !deferred_ram::pending.load() && !busy->readable());

    // memmove aliases both source and destination. Each copy retains the
    // then-current device intervals even though neither receipt can be read.
    auto left_tile=std::make_shared<Bytes>("abcdef");
    auto right_tile=std::make_shared<Bytes>("XYZ");
    publish_device_ram(base,6,left_tile);
    publish_device_ram(base+3,3,right_tile);
    copy_to_ram(base+2,g_ram+base,6);
    move_ram(base,base+4,4);
    fill_ram(base+4,'_',4);
    auto relocated=snapshot_deferred_ram_region(base,8);
    assert(relocated && !relocated->ready());
    left_tile->ready=right_tile->ready=true;
    const auto relocated_bytes=relocated->resolve();
    assert(std::string_view(reinterpret_cast<const char *>(relocated_bytes.data()),8)=="cXYZ____");
    ram_observe_all();
    fill_ram(base,'S',128);

    std::array<std::uint8_t,128> expected;
    expected.fill('S');
    unsigned seed=11;
    const auto random=[&] {return seed=1664525*seed+1013904223;};
    for(unsigned i=0;i<500;++i) {
        const auto first=random()%expected.size();
        const auto n=1+random()%(expected.size()-first);
        const char value=char('a'+i%26);
        if(i%5==0) {
            const auto from=random()%(expected.size()-n+1);
            move_ram(base+first,base+from,n);
            std::memmove(expected.data()+first,expected.data()+from,n);
        } else if(i%3) {
            auto source=std::make_shared<Bytes>(std::string(n,value));
            source->ready=true;
            publish_device_ram(base+first,n,source);
        } else fill_ram(base+first,value,n);
        if(i%5)std::fill_n(expected.begin()+first,n,value);
        assert(ld8(base+i%expected.size())==expected[i%expected.size()]);
        auto image=snapshot_deferred_ram_region(base,expected.size());
        if(image)assert(std::ranges::equal(image->resolve(),expected));
        else assert(std::ranges::equal(std::span(g_ram+base,expected.size()),expected));
    }
    ram_observe_all();
    assert(std::ranges::equal(std::span(g_ram+base,expected.size()),expected));

}
