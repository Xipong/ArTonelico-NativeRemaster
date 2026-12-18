#include "at1_archive_io.hpp"
#include "at1_archive_residency.hpp"
#include "ps2/disc.hpp"
#include "../fixtures/ee_ram_only.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <condition_variable>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
using namespace ps2;
using namespace std::chrono_literals;
constexpr std::array<std::string_view,8> names{
    "a.fp","b.fp","c.fp","d.fp","e.fp","f.fp","g.fp","fpack/battle.fp"};
constexpr unsigned first_name=0x1201000, destination=0x1601000, bytes=8;
constexpr unsigned descriptor(unsigned ordinal) {return 0x3e6d88+12*ordinal;}
constexpr unsigned name_address(unsigned ordinal) {return first_name+64*ordinal;}
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}

struct Gate {
    std::promise<void> entered,released;
    std::future<void> arrival=entered.get_future();
    std::shared_future<void> continuation=released.get_future().share();
    std::atomic<bool> open{};
    void hold() {entered.set_value();continuation.wait();}
    void await() {check(arrival.wait_for(2s)==std::future_status::ready,"warm read did not start");}
    void release() {if(!open.exchange(true))released.set_value();}
};
// Unblock the worker even if an assertion fails before its normal release.
struct HeldRead {
    std::shared_ptr<Gate> gate=std::make_shared<Gate>();
    ~HeldRead() {gate->release();}
};

struct Events {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::pair<std::uint64_t,unsigned>> completed,physical;
    void read(std::uint64_t mount,unsigned ordinal) {
        const std::lock_guard lock(mutex);
        physical.emplace_back(mount,ordinal);
    }
    void finish(std::uint64_t mount,unsigned ordinal) {
        {const std::lock_guard lock(mutex);completed.emplace_back(mount,ordinal);}
        changed.notify_all();
    }
    void await(std::uint64_t mount,unsigned ordinal,const char *why) {
        std::unique_lock lock(mutex);
        check(changed.wait_for(lock,2s,[&] {
            return std::ranges::find(completed,std::pair{mount,ordinal})!=completed.end();
        }),why);
    }
    unsigned reads(std::uint64_t mount,unsigned ordinal) {
        const std::lock_guard lock(mutex);
        return std::ranges::count(physical,std::pair{mount,ordinal});
    }
};
auto events=std::make_shared<Events>();

// Only the installed-disc boundary is controlled. Requests use the production
// residency owner, warm worker, demand transfer and guest publication code.
struct Mount {
    std::uint64_t revision;
    std::shared_ptr<Events> log=events;
    at1::archive_residency::Cache cache{names.size(),64};
    std::array<std::atomic<unsigned>,names.size()> validations{};
    std::array<std::atomic<bool>,names.size()> valid{};
    std::array<std::shared_ptr<Gate>,names.size()> gates{};
    explicit Mount(std::uint64_t id):revision(id) {for(auto &value:valid)value=true;}
    disc::AssetBytes read(disc::ArchiveMember member,bool speculative=false) {
        return cache.acquire(member.ordinal,member.bytes,[&] {
            ++validations[member.ordinal];
            check(valid[member.ordinal],"mounted source changed");
        },[&](auto *out) {
            log->read(revision,member.ordinal);
            if(auto gate=gates[member.ordinal])gate->hold();
            std::fill_n(out,member.bytes,std::uint8_t(16*revision+member.ordinal));
        },speculative);
    }
};
auto mounted=std::make_shared<Mount>(1);
bool admit_warm=true;
}

namespace ps2 {
void sync_iop() {}
namespace iop::kernel {
std::uint64_t now() {return 0;}
std::uint64_t usec_to_cycles(std::uint64_t us) {return us;}
}
namespace disc {
std::optional<ArchiveMember> archive_member(std::string_view name) {
    const auto found=std::ranges::find(names,name);
    if(found==names.end())return {};
    return ArchiveMember{static_cast<std::uint32_t>(found-names.begin()),bytes};
}
std::uint64_t mount_revision() {return mounted->revision;}
bool native_read_current(std::uint64_t generation) {return generation==mounted->revision;}
std::function<void()> prepare_archive_warm(ArchiveMember member) {
    auto pin=mounted;
    if(!admit_warm || !pin->cache.can_warm(member.ordinal,member.bytes))return {};
    return [pin,member] {
        (void)pin->read(member,true);
        pin->log->finish(pin->revision,member.ordinal);
    };
}
ArchiveRead prepare_archive_read(ArchiveMember member) {
    return {mounted->revision,[pin=mounted,member] {return pin->read(member);}};
}
}
}

namespace {
void warm(unsigned ordinal) {at1_archive_io::warm_source(name_address(ordinal));}
void demand(unsigned ordinal) {
    Cpu cpu{};
    cpu.r[19].d[0]=destination;
    cpu.r[18].d[0]=descriptor(ordinal)+8;
    cpu.r[17].d[0]=descriptor(ordinal);
    cpu.r[20].d[0]=name_address(ordinal);
    cpu.r[2].w[0]=0xffffffffu; // standalone allocation, no guest cache slot
    at1_archive_io::transfer(cpu);
    for(unsigned i=0;i<bytes;++i)
        check(ld8(destination+i)==16*mounted->revision+ordinal,"demand published another mount or member");
    check(ld8(destination+bytes)==0xa5,"demand wrote beyond its allocated extent");
}
void unchanged(const std::vector<std::uint8_t> &ram) {
    check(std::equal(ram.begin(),ram.end(),g_ram),"optional preparation changed guest RAM");
    check(!at1_archive_io::busy(),"optional preparation created a guest drive request");
}
}

namespace {
constexpr unsigned member_base=0x100000, query=0x200000;
unsigned member_name(unsigned i) {return member_base+64*i;}
void set_name(unsigned at,std::string_view text) {
    check(text.size()<64,"fixture name exceeds guest field");
    copy_to_ram(at,text.data(),text.size());
    st8(at+unsigned(text.size()),0);
}
void packed_choices() {
    using namespace at1_archive_io;
    const std::string stem="res/TIM/test/packed.tm2";
    set_name(query,stem);
    std::array<PackedMember,4> rows{};
    const std::array<std::string_view,4> suffixes{"",".abc",".lzr",".zzz"};
    for(unsigned i=0;i<rows.size();++i) {
        rows[i]={member_name(i),0x310000+12*i,i};
        set_name(member_name(i),stem+std::string(suffixes[i]));
        st32(0x409da8+12*i,name_address(i));
    }
    const auto expect=[&](auto members,unsigned index,bool compressed) {
        const auto source=resolve(members,query);
        check(source.root_name==name_address(index) && source.member_row==rows[index].row &&
              source.compressed==compressed,"packed resolution precedence changed");
    };
    expect(rows,2,true);
    expect(std::span(rows).first(2),0,false);
    expect(std::span(rows).first(1),0,false);
    const auto missing=resolve(std::span(rows).last(1),query);
    check(!missing.compressed && !missing.member_row && missing.root_name==query,"prefix mistaken for member");
    set_name(query,stem+".lzr");
    expect(rows,2,false);
    set_name(query,std::string(63,'z'));
    check(!resolve(rows,query).member_row,"maximal guest name crossed its bound");
}

void benchmark_resolution() {
    using namespace at1_archive_io;
    constexpr unsigned count=8021,runs=200000;
    std::vector<PackedMember> rows;
    for(unsigned i=0;i<count;++i) {
        char name[64];
        std::snprintf(name,sizeof(name),"res/TIM/test/asset-%05u.tm2%s",i,i%2?".lzr":"");
        set_name(member_name(i),name);
        rows.push_back({member_name(i),0x310000+12*i,0});
    }
    st32(0x409da8,name_address(0));
    for(unsigned key:{4000u,4001u,count}) {
        char name[64];
        std::snprintf(name,sizeof(name),"res/TIM/test/asset-%05u.tm2",key);
        set_name(query,name);
        std::uint64_t total=0;
        const auto before=std::clock();
        for(unsigned i=0;i<runs;++i) {
            const auto result=resolve(rows,query);
            total+=result.member_row+result.compressed;
        }
        const auto elapsed=std::clock()-before;
        const auto expected=key<count?rows[key].row+key%2:0;
        check(total==std::uint64_t(runs)*expected,"benchmark resolved wrong member");
        std::printf("key=%u ns/resolve=%.3f\n",key,elapsed*1e9/CLOCKS_PER_SEC/runs);
    }
}
}
int main(int argc,char **) try {
    packed_choices();
    if(argc>1) {benchmark_resolution();return 0;}
    for(unsigned i=0;i<names.size();++i) {
        std::copy(names[i].begin(),names[i].end(),g_ram+name_address(i));
        st32(descriptor(i)+8,bytes);
    }
    fill_ram(destination,0xa5,bytes+1);

    // A semantic hint cannot displace real resolved work. The unrelated
    // demand path must complete while the optional worker remains blocked.
    {
        HeldRead first;
        mounted->gates[0]=first.gate;
        warm(0);first.gate->await();
        warm(1);
        at1_archive_io::warm_battle_resources();
        auto required=std::async(std::launch::async,[] {demand(3);});
        const bool independent=required.wait_for(2s)==std::future_status::ready;
        if(!independent)first.gate->release();
        required.get();
        check(independent,"demand waited behind optional storage work");
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
        first.gate->release();
        events->await(1,1,"field hint displaced a demand plan");
        check(events->reads(1,0)==1 && events->reads(1,1)==1 && events->reads(1,7)==0,
              "field hint displaced or duplicated demand preparation");
        unchanged(ram);
    }

    // Replace a queued plan while its predecessor is still in storage.
    {
        HeldRead first;
        mounted->gates[4]=first.gate;
        warm(4);first.gate->await();
        warm(2);warm(5);
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
        first.gate->release();
        events->await(1,5,"new resolved request did not replace the queued plan");
        check(events->reads(1,2)==0 && events->reads(1,5)==1,"obsolete queued resource was read");
        unchanged(ram);
        const auto validations=mounted->validations[5].load();
        demand(5);
        check(events->reads(1,5)==1 && mounted->validations[5]==validations+1,
              "demand reread prepared bytes or skipped source validation");
        mounted->valid[5]=false;
        fill_ram(destination,0xa5,bytes);
        bool rejected=false;
        try {demand(5);} catch(const std::runtime_error &) {rejected=true;}
        check(rejected && ld8(destination)==0xa5,"invalid prepared source reached guest RAM");
    }

    // Reset must cancel queued work before the new mount's first field hint.
    // The executing old job pins only its old cache and cannot publish RAM.
    {
        HeldRead first;
        mounted->gates[6]=first.gate;
        warm(6);first.gate->await();warm(2);
        const std::weak_ptr<Mount> old=mounted;
        at1_archive_io::reset();
        mounted=std::make_shared<Mount>(2);
        check(!old.expired(),"executing job lost its mounted source");
        at1_archive_io::warm_battle_resources();
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
        first.gate->release();
        events->await(2,7,"reset left stale queued work blocking the new field hint");
        check(events->reads(1,2)==0 && events->reads(1,6)==1 && old.expired(),
              "reset retained queued work or the obsolete mount");
        unchanged(ram);
        demand(7);
        check(events->reads(2,7)==1,"new mount demand missed its prepared battle resource");
    }
    // Two observed A/B/C transitions teach B -> C. With B already
    // resident, the worker still has to wake for C alone.
    at1_archive_io::reset();
    mounted=std::make_shared<Mount>(3);
    admit_warm=false;
    for(unsigned member:{0u,1u,2u,0u,1u,2u,0u})warm(member);
    demand(1);
    admit_warm=true;
    warm(1);
    events->await(3,2,"resident current root suppressed its predicted successor");
    check(events->reads(3,1)==1 && events->reads(3,2)==1,"incorrect predicted read count");
    at1_archive_io::reset();
    std::cout << "archive warm service: demand priority, replacement, reset, mount lifetime, validation and guest invariance PASS\n";
} catch(const std::exception &error) {
    at1_archive_io::reset();
    std::cerr << error.what() << '\n';
    return 1;
}
