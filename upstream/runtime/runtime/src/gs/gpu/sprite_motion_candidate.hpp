#pragma once
#include "sprite_translation.hpp"
#include <optional>

namespace ps2::gs::isolated_replay {
// A diagnostic proposal, NOT authorization to present a frame. Source addresses
// can be reused between captures; origin + sprite matrix is not the full camera.
struct SpriteMotionCandidate {
    float dx{},dy{};
    static constexpr bool presentation_safe=false;
};
// Capture is the owned at1_scene_capture::Frame shape. Kept generic so this
// consumer cannot include guest RAM/CPU access or call the original draw path.
template<class Capture>
std::optional<SpriteMotionCandidate> sprite_motion_candidate(
    const Capture &a,const at1_scene_provenance::GpuReceipt &ra,
    const Capture &b,const at1_scene_provenance::GpuReceipt &rb,float alpha) {
    if(!std::isfinite(alpha)||alpha<0||alpha>1||!a.transaction||
       a.transaction==~std::uint64_t{}||b.transaction!=a.transaction+1||
       a.source_frame==~std::uint64_t{}||b.source_frame!=a.source_frame+1||
       !a.scratch_epoch||a.scratch_epoch!=b.scratch_epoch||
       !a.serial_floor||a.serial_floor!=b.serial_floor||
       a.serial_floor!=at1_scene_provenance::minimum_serial.load()||
       !a.table_unchanged||!b.table_unchanged||!a.actor_positions_restored||!b.actor_positions_restored||
       !a.origin_unchanged||!b.origin_unchanged||a.origin_before!=a.origin_after||
       b.origin_before!=b.origin_after||a.origin_before!=b.origin_before||
       a.sprite_overflow||b.sprite_overflow||a.sprite_rejected||b.sprite_rejected)return {};
    const auto bind=[](const Capture &f,const auto &r) {
        const auto &p=r.source;const auto &id=p.identity;
        if(!r.queue_completed||!r.submission||!p.serial||
           p.serial<at1_scene_provenance::minimum_serial.load()||!p.bound||p.rejected||
           id.transaction!=f.transaction||id.source_frame!=f.source_frame||
           id.actor_slot>=f.actors.size()||!id.actor_address||!id.component_address||
           f.actors[id.actor_slot].source_address!=id.actor_address||f.sprite_count>f.sprites.size())return -1;
        int found=-1;
        for(unsigned i=0;i<f.sprite_count;++i){const auto &s=f.sprites[i];
            if(s.actor_slot==id.actor_slot&&s.actor_address==id.actor_address&&
               s.component_address==id.component_address&&s.component_index==id.component_index&&s.scratch_offset==p.offset){
                if(found!=-1)return -1;
                found=int(i);
            }
        }return found;
    };
    const int ia=bind(a,ra),ib=bind(b,rb);if(ia<0||ib<0)return {};
    const auto &x=ra.source.identity,&y=rb.source.identity;
    if(x.actor_slot!=y.actor_slot||x.actor_address!=y.actor_address||
       x.component_address!=y.component_address||x.component_index!=y.component_index||
       ra.submission>=rb.submission||ra.source.serial>=rb.source.serial)return {};
    const auto &generation_a=a.actors[x.actor_slot].registry_revision;
    const auto &generation_b=b.actors[y.actor_slot].registry_revision;
    if(!generation_a.epoch||!generation_a.revision||generation_a!=generation_b)return {};
    const auto &sa=a.sprites[ia],&sb=b.sprites[ib];
    if(sa.local_vertices!=sb.local_vertices||sa.transform!=sb.transform||
       sa.view_projection!=sb.view_projection||sa.model_basis!=sb.model_basis||
       !std::equal(sa.projected_origin.begin()+8,sa.projected_origin.end(),sb.projected_origin.begin()+8)||ra.setup!=rb.setup||
       ra.shape[1]!=1||rb.shape[1]!=1)return {};
    // Only translation. Reject UV, color, depth, size, material or state changes.
    // setup index and packed bounds are allocation/position data, not material.
    for(unsigned i=1;i<ra.shape.size();++i)if(i<2||i>5)
        if(ra.shape[i]!=rb.shape[i])return {};
    const float ax=std::bit_cast<float>(ra.shape[4]),ay=std::bit_cast<float>(ra.shape[5]);
    const float bx=std::bit_cast<float>(rb.shape[4]),by=std::bit_cast<float>(rb.shape[5]);
    // This experiment has no cut/teleport owner. Reject large *endpoint*
    // differences, even for a small interpolation weight in the same tile.
    const float dx=bx-ax,dy=by-ay;
    if(!std::isfinite(dx)||!std::isfinite(dy)||std::abs(dx)>4.f||std::abs(dy)>4.f)return {};
    return SpriteMotionCandidate{dx*alpha,dy*alpha};
}
// Diagnostic owned replay only. Caller must never promote success to proof of
// actor generations, full-camera continuity, background coverage or safe display.
template<class Submission,class Capture>
bool replay_sprite_candidate(Submission &owned,const Capture &a,const at1_scene_provenance::GpuReceipt &ra,
                             const Capture &b,const at1_scene_provenance::GpuReceipt &rb,
                             float alpha,unsigned scale,unsigned tile,unsigned raster_pipeline) {
    const auto candidate=sprite_motion_candidate(a,ra,b,rb,alpha);
    return candidate&&translate_sprite(owned,ra,candidate->dx,candidate->dy,scale,tile,raster_pipeline);
}
}
