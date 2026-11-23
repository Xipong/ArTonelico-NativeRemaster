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

namespace ps2::at1_battle_particle_ingress {
namespace {
namespace binding=at1_battle_particle_binding;
namespace scene=gs::authored_scene;
namespace assets=at1_native_effect_assets;
namespace source=binding::source;
using Stamp=scene::transport::Stamp;
namespace ordered=gs::battle_particle_ordered;
constexpr source::model::ClipTransform chart{1728*16,1824*16,640,448};
constexpr source::model::Scissor scissor{0,0,639,447};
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
    bank.entries[slot]={stamp,lease->material,{call->input.particle,call->cosine},ld64(packet+16),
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
        // The ordered consumer verifies the inherited full-world clip at the
        // original draw position. That policy clips to the native attachment,
        // not to the central 4:3 projection of an explicit source rectangle.
        try { group=source::author(chart,qa ? std::nullopt : std::optional{scissor},image,
                                   std::span(evaluations.data(),count)); }
        catch (const std::bad_alloc &) {}
        if (group) {
            deliver(sent,first); // publish every earlier legacy operation first
            sent=first;
            if (qa) {
                // One claim per complete EOP range. A foreign/unrecognized
                // group stays at its original position, even in mixed DMA.
                if (ee_author() && ordered::offer(stamp,std::move(*group),data.subspan(16*first,16*(last-first)))) sent=last;
            } else if (scene::stage_for_cutover(stamp,std::move(*group))) {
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
