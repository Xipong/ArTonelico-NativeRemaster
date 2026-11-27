#include "at1_battle_particle_ingress.hpp"
#include "at1_battle_particle_binding.hpp"
#include "at1_native_effect_assets.hpp"
#include "authored_scene.hpp"
#include "battle_particle_ordered.hpp"
#include "ps2/system.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "../kernel.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_map>

namespace ps2::at1_battle_particle_ingress {
namespace {
namespace binding=at1_battle_particle_binding;
namespace scene=gs::authored_scene;
namespace assets=at1_native_effect_assets;
namespace source=binding::source;
using Stamp=scene::transport::Stamp;
namespace ordered=gs::battle_particle_ordered;
constexpr source::model::ClipTransform chart{1728*16,1824*16,640,448};
using ordered::header, ordered::registers, ordered::without_kick, ordered::bank_qwc, ordered::primitive_qwc;
struct ListLink { std::uint32_t context{}, record{}, next{}; };
struct Pending {
    Stamp stamp{};
    source::model::Image material{};
    source::Evaluation evaluation{};
    std::uint64_t texture{};
    scratch_revision::LaneSnapshot header_owner{}, regs_owner{}, image_owner{};
    ListLink list{};
};
struct Bank {
    unsigned begin=bank_qwc, end{};
    std::array<Pending,bank_qwc> entries;
    void clear() noexcept {
        for (unsigned i=begin;i<end;++i) entries[i]={};
        begin=bank_qwc; end=0;
    }
};
using Banks=std::array<Bank,2>;
thread_local std::unique_ptr<Banks> pending;

std::optional<unsigned> bank_index(std::uint32_t address) noexcept {
    if (address==0x80000000u || address==0x80002000u) return unsigned((address>>13)&1u);
    return {};
}
std::uint64_t word(std::span<const std::uint8_t> data,unsigned qwc,unsigned slot=0) noexcept {
    std::uint64_t result;
    std::memcpy(&result,data.data()+16*qwc+8*slot,8);
    return result;
}
bool ee_author() noexcept {
    return kernel::current_thread()>=0 && !kernel::in_handler() && gs::queue::active() &&
           gs::queue::role()==gs::queue::Role::Emulation;
}
struct Lifetime {
    std::uint64_t birth;
    std::uint32_t pool, countdown;
    std::int32_t remaining;
    std::uint16_t age{};
    Stamp linked{};
};
struct Lifetimes {
    std::uint64_t machine{};
    std::unordered_map<std::uint32_t,Lifetime> records;
};
thread_local Lifetimes lifetimes;
std::atomic<std::uint64_t> next_birth{1};
std::uint64_t new_birth() noexcept {
    auto next=next_birth.load(std::memory_order_relaxed);
    do {
        if (next>UINT32_MAX) return 0; // high 32 bits of the part are its author namespace
    } while (!next_birth.compare_exchange_weak(next,next+1,std::memory_order_relaxed));
    return next;
}
bool current_lifetimes() noexcept {
    // The existing EE scratch ownership epoch is revoked before machine RAM
    // is restored/reset. No guest clock or serialized state can resurrect a
    // prior birth, even if all pool/record bytes and addresses are identical.
    const auto machine=scratch_revision::snapshot64(0).epoch;
    if (machine!=lifetimes.machine) {
        lifetimes.records.clear();
        lifetimes.machine=machine;
    }
    return machine!=0;
}
std::uint64_t birth_for(std::uint32_t record, Stamp stamp) noexcept {
    if (!current_lifetimes()) return 0;
    const auto it=lifetimes.records.find(record);
    if (it==lifetimes.records.end()) return 0;
    const auto &life=it->second;
    if (!stamp || life.linked!=stamp || ld16(record+10)!=life.age ||
        ld32(life.countdown)!=std::bit_cast<std::uint32_t>(life.remaining)) return 0;
    return life.birth;
}
enum class Route { synchronous, ordered, mixed, original };
Route route() noexcept {
    static const auto value=[] {
        const auto *v=std::getenv("AT1_BATTLE_PARTICLE_ORDERED_QA");
        if (v && std::strcmp(v,"1")==0) return Route::ordered;
        if (v && std::strcmp(v,"mixed")==0) return Route::mixed;
        if (v && std::strcmp(v,"original")==0) return Route::original;
        return Route::synchronous;
    }();
    return value;
}
}

void spawn(const Cpu &cpu) noexcept {
    if (route()==Route::original || !current_lifetimes()) return;
    const auto slot=binding::spawning_slot(cpu);
    if (!slot) { lifetimes.records.clear(); return; }
    // Every spawn first revokes the old occupant, even if the guest duration
    // and recipe are identical or the new particle takes the unsorted route.
    lifetimes.records.erase(slot->record);
    const auto remaining=std::bit_cast<std::int32_t>(cpu.r[14].w[0]);
    if (!ee_author() || !remaining || !ld32(cpu.r[29].w[0]+20) || lifetimes.records.size()>=8192) return;
    if (const auto id=new_birth()) {
        try { lifetimes.records.emplace(slot->record,Lifetime{id,slot->pool,slot->countdown,remaining}); }
        catch (const std::bad_alloc &) {} // draw normally, without motion
    }
}

void advance(const Cpu &cpu) noexcept {
    if (lifetimes.records.empty() || !current_lifetimes()) return;
    const auto slot=binding::updating_slot(cpu);
    if (!slot) { lifetimes.records.clear(); return; }
    const auto it=lifetimes.records.find(slot->record);
    if (it==lifetimes.records.end()) return;
    auto &life=it->second;
    const auto remaining=std::bit_cast<std::int32_t>(ld32(slot->countdown));
    const auto age=cpu.r[15].w[0];
    if (!ee_author() || life.pool!=slot->pool || life.countdown!=slot->countdown || !remaining ||
        remaining!=(life.remaining>0 ? life.remaining-1 : life.remaining) ||
        ld16(slot->record+10)!=life.age || age!=unsigned(life.age)+1 || age>UINT16_MAX) {
        lifetimes.records.erase(it);
        return;
    }
    life.remaining=remaining;
    life.age=static_cast<std::uint16_t>(age);
    life.linked={}; // the source may cull this update before the sorted list
}

void link_sorted(const Cpu &cpu) noexcept {
    if (lifetimes.records.empty() || !ee_author() || !current_lifetimes()) return;
    const auto slot=binding::updating_slot(cpu);
    if (!slot) return;
    const auto it=lifetimes.records.find(slot->record);
    if (it==lifetimes.records.end()) return;
    const auto buckets=ld32(slot->pool+48);
    const auto head=cpu.r[14].d[0];
    auto &life=it->second;
    if (!binding::ram_span(buckets,4096*8,16) || head<buckets || head>=buckets+4096*8 || ((head-buckets)&7) ||
        life.pool!=slot->pool || life.countdown!=slot->countdown || !life.age || ld8(slot->pool+52) ||
        ld32(slot->record+4)!=11 || ld16(slot->record+10)!=life.age ||
        ld32(slot->countdown)!=std::bit_cast<std::uint32_t>(life.remaining)) return;
    life.linked=scene::source_stamp(frame_count());
}

void clear_pool(const Cpu &cpu) noexcept {
    if (lifetimes.records.empty() || !current_lifetimes()) return;
    const auto pool=cpu.r[4].d[0]+binding::pool_offset;
    std::erase_if(lifetimes.records,[pool](const auto &item) {return item.second.pool==pool;});
}

void record_rotated(const Cpu &cpu) noexcept {
    if (!ee_author()) return;
    const auto selected=route();
    if (selected==Route::original) return;
    const auto stamp=scene::source_stamp(frame_count());
    const bool mixed=selected==Route::mixed;
    const auto call=mixed ? binding::read_rotated_call(cpu) : binding::read_projected_call(cpu);
    if (!stamp || !call) return;
    if (mixed && (call->owner!=binding::DrawOwner::particle_list || call->input.draw_mode!=3 ||
                  call->fog!=255 || ld32(0x00c26aa0))) return;
    const auto offset=cpu.r[16].w[0]-kScratchpadBase;
    const auto slot=(offset&0x1fff)/16;
    if (!pending) pending.reset(new (std::nothrow) Banks{});
    if (!pending) return;
    auto &bank=(*pending)[offset/0x2000];
    // A new bank starts on qword zero after its preceding DMA ownership ends.
    if (!slot || (bank.begin<bank.end && bank.entries[bank.begin].stamp!=stamp)) bank.clear();
    bank.entries[slot]={};
    const assets::ImageId id{call->input.image};
    if (mixed ? !assets::authored_tim2(id) : id.value!=assets::eff1_id) return;
    const auto lease=assets::session().resident_tim2(id);
    const auto packet=cpu.r[16].w[0];
    if (!lease || ld64(packet)!=header || ld64(packet+8)!=registers) return;
    // Original projection writes the remaining nine quadwords later. A
    // write to these three already-authored lanes revokes the claim even if
    // another writer happens to emit identical tag and texture words.
    ListLink link;
    if (mixed) {
        // These operands have been checked by read_rotated_call. The retail
        // list continues at record->next after its rotated writer returns.
        const auto record=cpu.r[17].w[0];
        link={ld32(cpu.r[29].w[0]+80),record,ld32(record)};
    }
    const auto birth=mixed ? 0 : birth_for(cpu.r[17].w[0],stamp);
    bank.entries[slot]={stamp,lease->material,{call->input.particle,call->cosine,birth},ld64(packet+16),
        scratch_revision::snapshot64(offset),scratch_revision::snapshot64(offset+8),scratch_revision::snapshot64(offset+16),link};
    bank.begin=std::min(bank.begin,slot);
    bank.end=std::max(bank.end,slot+1);
}

void retire_transfer(std::uint32_t address,std::size_t bytes) noexcept {
    if (!pending || !(address&0x80000000u) || !bytes) return;
    const auto offset=address&(kScratchpadSize-1);
    if (offset<0x2000 || bytes>kScratchpadSize-offset) (*pending)[0].clear();
    if (offset>=0x2000 || bytes>0x2000-offset) (*pending)[1].clear();
}

bool deliver_ordered(std::uint32_t address,std::span<const std::uint8_t> data,DeliverLegacy legacy) {
    const auto bank_id=bank_index(address);
    if (!pending || !bank_id || !legacy || (data.size()&15u) || data.size()>16*bank_qwc || !ee_author() ||
        (!gs::queue::vu_active() && !gif::native_ui_transfer_ready())) return false;
    auto &bank=(*pending)[*bank_id];
    if (bank.begin>=bank.end) return false;
    const auto stamp=scene::source_stamp(frame_count());
    const unsigned qwc=data.size()/16;
    // Validate complete tags in this transport, only to locate order
    // boundaries. Geometry, textures and blend state come from the author.
    // Never split a Path3 packet before EOP (another path may interleave).
    std::array<bool,bank_qwc> candidate{};
    // Scratch ownership proves the packet, not the resource named by it.
    // Resolve current generations once per admitted material on the EE owner.
    std::array<std::optional<std::uint64_t>,2> live_generations;
    const auto live_image = [&](const source::model::Image &image) {
        const assets::ImageId id{image.ordinal};
        if (!assets::authored_tim2(id)) return false;
        auto &generation=live_generations[id.value-assets::eff1_id];
        if (!generation) {
            const auto live=assets::session().resident_tim2(id);
            generation=live ? live->material.generation : 0;
        }
        return *generation && *generation==image.generation;
    };
    bool any=false, boundary=true;
    for (unsigned i=0;i<qwc;) {
        const std::uint64_t tag=word(data,i);
        const unsigned nloop=tag&0x7fff, mode=(tag>>58)&3, nreg=(tag>>60)?tag>>60:16;
        const auto length=1+(mode==0 ? nloop*nreg : mode==1 ? (nloop*nreg+1)/2 : nloop);
        if (length>qwc-i) return false;
        const auto &item=bank.entries[i];
        if (length==primitive_qwc && boundary && item.stamp==stamp && item.stamp && tag==header &&
            scratch_revision::matches64(item.header_owner) && scratch_revision::matches64(item.regs_owner) &&
            scratch_revision::matches64(item.image_owner) &&
            word(data,i,1)==registers && word(data,i+1)==item.texture && live_image(item.material)) any=candidate[i]=true;
        boundary=(tag&0x8000u)!=0;
        i+=length;
    }
    if (!any) return false;
    const auto selected=route();
    unsigned sent=0;
    const auto deliver=[&](unsigned from,unsigned to) { if (to>from) legacy(data.data()+16*from,to-from); };
    if (selected==Route::mixed) {
        // Experiment only: two adjoining complete packets from one linked
        // retail list, in 231 -> 232 order. Do not cut either half alone or
        // move it across a foreign packet, path frontier or failed claim.
        constexpr unsigned pair_qwc=2*primitive_qwc;
        bool handled=false;
        for (unsigned first=0;first+pair_qwc<=qwc;++first) {
            const auto second=first+primitive_qwc;
            if (!candidate[first] || !candidate[second]) continue;
            const auto &a=bank.entries[first], &b=bank.entries[second];
            if (a.material.ordinal!=assets::eff1_id || b.material.ordinal!=assets::eff2_id ||
                a.material.generation==b.material.generation || !a.list.context ||
                a.list.context!=b.list.context || a.list.next!=b.list.record) continue;
            const std::array draws{source::BoundEvaluation{&a.evaluation,&a.material},
                                   source::BoundEvaluation{&b.evaluation,&b.material}};
            std::optional<source::model::Group> group;
            try { group=source::author_ordered(chart,std::nullopt,draws); }
            catch (const std::bad_alloc &) {}
            if (!group) continue;
            deliver(sent,first);
            handled=true;
            sent=first;
            if (ee_author() && ordered::offer(stamp,std::move(*group),data.subspan(16*first,16*pair_qwc)))
                sent=first+pair_qwc;
            first+=pair_qwc-1;
        }
        if (handled) deliver(sent,qwc);
        return handled;
    }
    const bool qa=selected==Route::ordered;
    std::array<source::Evaluation,bank_qwc/primitive_qwc> evaluations;
    std::array<std::uint8_t,bank_qwc*16> state_only;
    for (unsigned first=0;first<qwc;) {
        if (!candidate[first]) { ++first; continue; }
        const auto &image=bank.entries[first].material;
        unsigned count=0,last=first;
        do {
            evaluations[count++]=bank.entries[last].evaluation;
            last+=primitive_qwc;
        } while (last<qwc && candidate[last] && bank.entries[last].material.generation==image.generation &&
                 bank.entries[last].material.ordinal==image.ordinal);
        std::optional<source::model::Group> group;
        // Both render routes prove the inherited full-world clip before the
        // cut. A literal source rectangle would crop the wide attachment.
        try { group=source::author(chart,std::nullopt,image,std::span(evaluations.data(),count)); }
        catch (const std::bad_alloc &) {}
        if (group) {
            deliver(sent,first); // publish every earlier legacy operation first
            sent=first;
            if (qa) {
                // One claim per complete EOP range. A foreign/unrecognized
                // group stays at its original position, even in mixed DMA.
                if (ee_author() && ordered::offer(stamp,std::move(*group),data.subspan(16*first,16*(last-first)))) sent=last;
            } else if (scene::stage_for_cutover(stamp,std::move(*group),scene::Cutover::battle_particle)) {
                std::memcpy(state_only.data(),data.data()+16*first,16*(last-first));
                for (unsigned i=0;i<count;++i)
                    std::memcpy(state_only.data()+16*i*primitive_qwc+8,&without_kick,8);
                legacy(state_only.data(),last-first);
                sent=last;
                if (tail_trace::includes(stamp.scene)) std::fprintf(stderr,
                    "[authored-particle-cut] frame=%llu image=%u first=%u retired=%u\n",
                    static_cast<unsigned long long>(stamp.scene),unsigned(image.ordinal),first,count);
            }
        }
        first=last;
    }
    deliver(sent,qwc); // includes every refused or unrecognized run
    return true;
}

} // namespace ps2::at1_battle_particle_ingress
