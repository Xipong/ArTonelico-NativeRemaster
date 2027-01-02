#include "../fixtures/ram_probe.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cassert>
#include <latch>
#include <thread>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
std::uint8_t slow_ld8(std::uint32_t) {throw std::logic_error("read outside RAM");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::logic_error("read outside RAM");}
std::uint64_t slow_ld64(std::uint32_t) {throw std::logic_error("read outside RAM");}
void slow_st64(std::uint32_t,std::uint64_t) {throw std::logic_error("write outside RAM");}
}

static void check_register_spans() {
    using namespace ps2;
    constexpr auto edge=kRamSize-(2u<<ram_write_pages::shift);
    Cpu c{};
    c.r[29].w[0]=edge;
    c.r[16].d[0]=11;
    c.r[31].d[0]=22;
    assert(ram_policy::group_ram_writes(edge-8,16));
    store_gprs64<16,31>(c,29,-8);
    // Two live device values touch but do not cover the stack save. The
    // final byte then changes owners inside that previously clear gap.
    unsigned reads=0;
    const auto pixel=[&](auto *out){++reads;*out=7;};
    publish_ram_probe(edge-9,1,pixel);
    publish_ram_probe(edge+8,1,pixel);
    assert(ram_policy::group_ram_writes(edge-8,16));
    store_gprs64<16,31>(c,29,-8);
    assert(!reads && ld64(edge-8)==11 && ld64(edge)==22);
    publish_ram_probe(edge+7,1,pixel);
    assert(!ram_policy::group_ram_writes(edge-8,16));
    store_gprs64<16,31>(c,29,-8);
    assert(ld64(edge)==22 && !reads);
    assert(ram_policy::group_ram_writes(edge-8,16));
    assert(ld8(edge-9)==7 && ld8(edge+8)==7 && reads==2);
    bool read=false;
    publish_ram_probe(edge,8,[&](auto *out){read=true;std::memset(out,1,8);});
    load_gprs64<17,18>(c,29,-8);
    assert(read && c.r[17].d[0]==11 && c.r[18].d[0]==0x0101010101010101ull);
    // Only the second slot is tracked. Rewriting the same bytes must still
    // advance the proof even if the first page allows a direct store.
    store_gprs64<16,31>(c,29,-8);
    const auto revision=ram_revision::stamp(edge,8,true);
    assert(!ram_policy::group_ram_writes(edge-8,16));
    store_gprs64<16,31>(c,29,-8);
    assert(ram_revision::stamp(edge,8,false)>revision && ld64(edge)==22);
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

// A thread that drained its own writes may still have allocated RAM bookkeeping.
// Once another EE thread owns a publication, even disjoint guest accesses on
// the former owner must fail before reading or overwriting the backing array.
static void check_owner_handoff() {
    using namespace ps2;
    constexpr auto address=kRamSize-1;
    std::latch published{1},checked{1};
    std::thread owner([&] {
        auto pixel=std::make_shared<Bytes>("G");
        pixel->ready=true;
        publish_device_ram(address,1,pixel);
        published.count_down();
        checked.wait();
        // The last byte of this unaligned word is device-owned.
        assert((load<std::uint32_t>(g_ram+address-3)>>24)=='G');
    });
    published.wait();
    const auto rejects=[](auto access) {
        try { access(); }
        catch(const std::logic_error &) {return true;}
        return false;
    };
    // Empty and non-RAM observations remain no-ops, including on a
    // different thread. A real disjoint EE access must still reject.
    ram_observe(address,0);
    ram_overwrite(kRamSize,16);
    assert(rejects([]{(void)ld8(0);}));
    assert(rejects([]{store(g_ram,std::uint8_t{'!'});}));
    assert(rejects([]{Cpu c{};store_gprs64<16,31>(c,29,0);}));
    assert(rejects([&]{(void)ram_access_range(address,1);}));
    checked.count_down();
    owner.join();
    assert(!deferred_ram::pending.load());
}

static void check_writes_between_captures() {
    using namespace ps2;
    constexpr unsigned left=0x30000,middle=left+64,right=left+128;
    auto word=std::make_shared<Bytes>("RGBA");
    auto pixel=std::make_shared<Bytes>("P");
    word->ready=pixel->ready=true;
    fill_ram(left,0,right-left+1);
    publish_device_ram(left,4,word);
    publish_device_ram(right,1,pixel);
    assert(ld8(middle)==0);

    // Both publishing and moving a projection into a previously CPU-owned
    // gap must become visible, including to a read beginning in the gap.
    publish_device_ram(middle,1,pixel);
    assert(load<std::uint16_t>(g_ram+middle-1)==('P'<<8));
    assert(ld8(middle)=='P');
    move_ram(middle,left,4);
    assert(ram_uncontended_span(middle-1,4).size()==1);
    assert(ld32(middle)==0x41424752u);

    // Publishing in a cached gap invalidates it.
    assert(ld8(middle)=='R');
    bool complete=false;
    publish_ram_probe(middle,1,[&](auto *out){*out='C';complete=true;});
    assert(ld8(middle+1)=='G' && !complete);
    assert(ld8(middle)=='C' && complete);
    ram_observe_all();
    assert(ld8(left)=='R' && ld8(right)=='P');
}

// The access cache must preserve independent device intervals, including
// two alternating gaps and accesses that start outside but cross a boundary.
static void check_combined_owner_gaps() {
    using namespace ps2;
    constexpr unsigned base=0x40000;
    fill_ram(base,0,256);
    std::vector<unsigned> order;
    publish_ram_probe(base,1,[&](auto *out){*out='L';order.push_back(1);});
    auto pixel=std::make_shared<Bytes>("P");
    pixel->ready=true;
    publish_device_ram(base+64,1,pixel);
    publish_ram_probe(base+192,1,[&](auto *out){*out='R';order.push_back(2);});
    for(unsigned i=0;i<32;++i) {
        assert(ld32(base+32)==0 && ld32(base+96)==0);
    }
    assert(order.empty());
    assert(load<std::uint16_t>(g_ram+base+63)==('P'<<8));
    assert(order.empty());
    assert(ld8(base+32)==0 && ld8(base+96)==0);
    // A new projection in a cached gap leaves disjoint intervals alone.
    publish_ram_probe(base+32,1,[&](auto *out){*out='C';order.push_back(3);});
    assert(ld8(base+96)==0 && order.empty());
    assert(ld8(base+32)=='C' && (order==std::vector<unsigned>{3}));
    assert(ld8(base)=='L' && ld8(base+192)=='R');

    auto unreadable=std::make_shared<Bytes>("U");
    publish_device_ram(base+8,1,unreadable);
    publish_device_ram(base+128,1,unreadable);
    assert(ld8(base+48)==0);
    store_ram(base+52,std::uint8_t('Q'));
    move_ram(base+56,base+52,1);
    assert(ld8(base+56)=='Q' && !unreadable->readable());
    // A fresh device publication must invalidate the cached gap,
    // including an unaligned read whose first byte is still CPU-owned.
    publish_device_ram(base+48,1,pixel);
    assert(load<std::uint16_t>(g_ram+base+47)==('P'<<8));
    fill_ram(base,0,256);
    assert(!deferred_ram::pending.load() && !unreadable->readable());

    // Replacing an exact interval changes the receipt, even if its old
    // source was never ready. The last writer alone supplies the bytes.
    auto obsolete=std::make_shared<Bytes>("old!");
    std::weak_ptr<Bytes> held=obsolete;
    publish_device_ram(base,4,obsolete);
    obsolete.reset();
    auto replacement=std::make_shared<Bytes>("new!");
    replacement->ready=true;
    publish_device_ram(base,4,replacement);
    assert(held.expired());
    assert(std::string_view(reinterpret_cast<char *>(ram_access_range(base,4)),4)=="new!");
    assert(!deferred_ram::pending.load());

    // Refresh a surviving tail and a middle slice without reading either.
    // The tail replacement starts at its own byte zero, not the old offset.
    auto full=std::make_shared<Bytes>("ABCDEF");
    auto tail=std::make_shared<Bytes>("xy");
    full->ready=tail->ready=true;
    publish_device_ram(base,6,full);
    publish_device_ram(base+2,2,std::make_shared<Bytes>("!!"));
    publish_device_ram(base+4,2,tail);
    publish_device_ram(base+2,2,tail);
    assert(std::string_view(reinterpret_cast<char *>(ram_access_range(base,6)),6)=="ABxyxy");
    assert(!deferred_ram::pending.load());
}

// A scalar may cross either end of a projection without starting inside it.
// At the physical RAM edge the owned interval ends at kRamSize, not address 0.
static void check_scalar_edges() {
    using namespace ps2;
    constexpr unsigned at=kRamSize-20;
    unsigned reads=0;
    publish_ram_probe(at,4,[&](auto *out) {++reads;std::memcpy(out,"EDGE",4);});
    ram_observe(at,0);
    ram_overwrite(at,0);
    ram_observe(UINT32_MAX-7,16); // Wrapped end does not alias low RAM.
    ram_observe(at-16,16);
    ram_overwrite(at+4,16);
    assert(reads==0 && deferred_ram::pending.load());
    ram_observe(at-15,16);
    assert(reads==1 && !deferred_ram::pending.load() && ld32(at)==0x45474445u);

    publish_ram_probe(kRamSize-1,1,[&](auto *out) {++reads;*out='X';});
    ram_overwrite(kRamSize-8,16);
    assert(reads==1 && !deferred_ram::pending.load());
    publish_ram_probe(kRamSize-1,1,[&](auto *out) {++reads;*out='X';});
    ram_observe(kRamSize-2,SIZE_MAX);
    assert(reads==2 && !deferred_ram::pending.load() && ld8(kRamSize-1)=='X');
}

int main() {
    check_scalar_edges();
    using namespace ps2;
    constexpr unsigned base=0x2000;
    std::memset(g_ram+base,'_',32);
    const auto publish=[&](unsigned at,std::string_view text) {
        auto source=std::make_shared<Bytes>(text);
        publish_device_ram(base+at,text.size(),source);
        return source;
    };
    auto left=publish(10,"abcde");
    auto right=publish(13,"XYZ");
    assert(!snapshot_deferred_ram_region(base+19,2));
    auto image=snapshot_deferred_ram_region(base+11,7);
    assert(image && !image->ready());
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
    assert(image->ready());
    // Mutating a byte outside the overlapping writes changes only live RAM.
    store_ram(base+17,std::uint8_t{'*'});
    assert(g_ram[base+11]=='_');
    store_ram(base+14,std::uint8_t{'?'});
    // Discard the live references. The recorder still owns the original slices.
    assert(ld8(base+14)=='?' && ld8(base+13)=='X' && ld8(base+15)=='Z');
    assert(ld8(base+11)=='b');
    std::weak_ptr<Bytes> held=right;
    left.reset();right.reset();
    assert(!held.expired());
    std::thread recorder([&] {
        const auto bytes=image->resolve();
        assert((std::string_view(reinterpret_cast<const char *>(bytes.data()),bytes.size())=="bcXYZ__"));
        assert(image->ready() && image->resolve().data()==bytes.data());
    });
    recorder.join();
    assert(held.expired());
    // A saturated writer revising a single byte cannot make this one-byte
    // observation retain an unbounded chain of older device versions.
    std::vector<std::weak_ptr<Bytes>> old;
    for(unsigned i=0;i!=256;++i)old.emplace_back(publish(3,"x"));
    auto latest=publish(3,"z");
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

    // A native capture bank can move before its GPU producer runs. Host RAM
    // under both projections is stale and must not be copied to the new bank.
    constexpr unsigned source_bank=0x10000, target_bank=0x110000, bank_size=640*448*3;
    fill_ram(source_bank,'S',bank_size);
    fill_ram(target_bank,'D',bank_size);
    auto bank=std::make_shared<Bytes>(std::string(bank_size,'P'));
    publish_device_ram(source_bank,bank_size,bank);
    move_ram(target_bank,source_bank,bank_size);
    assert(std::all_of(g_ram+target_bank,g_ram+target_bank+bank_size,[](auto b){return b=='D';}));
    auto held_bank=snapshot_deferred_ram_region(target_bank,bank_size);
    assert(held_bank && !held_bank->ready());
    fill_ram(source_bank,'N',bank_size);
    store_ram(target_bank+9,std::uint8_t('x'));
    bank->ready=true;
    const auto frozen=held_bank->resolve();
    assert(std::all_of(frozen.begin(),frozen.end(),[](auto b){return b=='P';}));
    assert(ld8(target_bank+8)=='P' && ld8(target_bank+9)=='x' && ld8(source_bank+8)=='N');
    ram_observe_all();

    // A real write observer runs after publishing device slices and before
    // storing CPU gaps. Its read must survive the subsequent physical move.
    fill_ram(target_bank,'D',16);
    auto observed_source=std::make_shared<Bytes>("projected-pixels");
    observed_source->ready=true;
    publish_device_ram(source_bank,16,observed_source);
    store_ram(source_bank+7,std::uint8_t('G'));
    static unsigned notified=0;
    scene_registry_revision::watch_world_page(target_bank>>ram_write_pages::shift,true);
    scene_source::world_write_observer=+[](unsigned at,unsigned size) {
        assert(at==target_bank && size==16);
        assert(ld8(at)=='p' && ld8(at+7)=='D');
        ++notified;
    };
    move_ram(target_bank,source_bank,16);
    scene_source::world_write_observer=nullptr;
    scene_registry_revision::watch_world_page(target_bank>>ram_write_pages::shift,false);
    assert(notified==1 && ld8(target_bank)=='p' && ld8(target_bank+7)=='G');
    ram_observe_all();

    // Materializing a copied slice inside a write observer must not
    // destroy CPU bytes still needed by the overlapping move.
    for(const bool backward : {false,true}) {
        const unsigned from=source_bank+(backward?0:2), to=source_bank+(backward?2:0);
        const auto offset=backward?0u:4u;
        copy_to_ram(from,"abcdef",6);
        auto pair=std::make_shared<Bytes>("XY");
        pair->ready=true;
        publish_device_ram(from+offset,2,pair);
        scene_registry_revision::watch_world_page(to>>ram_write_pages::shift,true);
        scene_source::world_write_observer=+[](unsigned at,unsigned size) {
            assert(size==6);
            ram_observe(at,size);
            ++notified;
        };
        move_ram(to,from,6);
        scene_source::world_write_observer=nullptr;
        scene_registry_revision::watch_world_page(to>>ram_write_pages::shift,false);
        const auto moved=std::string_view(reinterpret_cast<char *>(ram_access_range(to,6)),6);
        assert(moved==(backward?"XYcdef":"abcdXY"));
        ram_observe_all();
    }
    assert(notified==3);

    // Two uncovered spans alias each other's input when a mixed bank moves.
    // The global memmove direction must be retained across gaps as well.
    for(const bool backward : {false,true}) {
        const unsigned from=source_bank+(backward?0:3), to=source_bank+(backward?3:0);
        std::array<std::uint8_t,20> logical;
        for(unsigned i=0;i<logical.size();++i)logical[i]=std::uint8_t(i);
        copy_to_ram(source_bank,logical.data(),logical.size());
        for(unsigned offset : {0u,4u,9u,14u}) {
            auto version=std::make_shared<Bytes>(std::string(2,char(0x40+offset)));
            version->ready=true;
            publish_device_ram(from+offset,2,version);
            std::fill_n(logical.data()+(from-source_bank)+offset,2,std::uint8_t(0x40+offset));
        }
        std::memmove(logical.data()+(to-source_bank),logical.data()+(from-source_bank),16);
        move_ram(to,from,16);
        ram_observe_all(); // save-state/full-image observation after the move
        assert(std::ranges::equal(logical,std::span(g_ram+source_bank,logical.size())));
    }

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
    check_owner_handoff();
    check_register_spans();
    check_writes_between_captures();
    check_combined_owner_gaps();
}
