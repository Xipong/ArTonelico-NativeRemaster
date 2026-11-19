#include "sprite_motion_candidate.hpp"
#include "at1_scene_capture.hpp"
#include <cassert>
#include <iostream>
#include <functional>
struct Command {unsigned pipeline,x,y,param;};
struct Submission {std::uint64_t scene_submission{};std::vector<Command>commands;std::vector<unsigned>params,arena;};
using ps2::at1_scene_provenance::GpuReceipt;
using ps2::gs::isolated_replay::translate_sprite;
using Capture=ps2::at1_scene_capture::Frame;
int main() {
    Submission original;original.scene_submission=7;original.commands={{2,1,1,0}};
    original.params.resize(64);original.arena.resize(256,0);auto &a=original.arena;
    original.params[1]=64;original.params[2]=96;
    auto f=[](float v){return std::bit_cast<unsigned>(v);};
    a[65]=1;a[66]=2|(2<<16);a[67]=5|(5<<16);
    a[68]=f(2);a[69]=f(2);a[70]=f(4);a[71]=f(4);
    a[106]=a[107]=15<<16;
    GpuReceipt r;r.submission=7;r.queue_completed=true;r.source.serial=1;
    r.source.bound=true;r.source.count=1;r.groups_x=r.groups_y=1;
    std::copy_n(a.begin()+64,28,r.shape.begin());std::copy_n(a.begin()+96,40,r.setup.begin());
    std::copy(original.params.begin(),original.params.end(),r.params.begin());
    unsigned count=0;
    auto reject=[&](auto mutate,float dx=1,float dy=0,unsigned scale=1,unsigned tile=16){
        auto s=original;auto receipt=r;mutate(s,receipt);const auto before=s;
        assert(!translate_sprite(s,receipt,dx,dy,scale,tile,2));
        assert(s.arena==before.arena&&s.params==before.params);++count;
    };
    auto none=[](auto&,auto&){};
    reject([](auto&s,auto&){++s.scene_submission;});
    reject([](auto&,auto&r){r.queue_completed=false;});
    reject([](auto&,auto&r){r.source.serial=0;});
    reject([](auto&,auto&r){r.source.bound=false;});
    reject([](auto&,auto&r){r.source.rejected=true;});
    reject([](auto&,auto&r){r.source.command=10;});
    reject([](auto&s,auto&){s.commands[0].pipeline=3;});
    reject([](auto&s,auto&){s.commands[0].param=1;});
    reject([](auto&s,auto&){s.commands[0].x=2;});
    reject([](auto&s,auto&){s.params.pop_back();});
    reject([](auto&s,auto&){s.params[40]=1;});
    reject([](auto&s,auto&){s.arena[68]=0;});
    reject([](auto&s,auto&){s.arena[100]=1;});
    reject([](auto&,auto&r){r.source.batch=1;});
    reject([](auto&,auto&r){r.source.count=0;});
    reject([](auto&s,auto&r){s.arena[65]=r.shape[1]=0;});
    reject([](auto&s,auto&r){s.arena[70]=r.shape[6]=0;});
    reject([](auto&s,auto&r){s.arena[66]=r.shape[2]=0;});
    reject([](auto&s,auto&r){s.params[1]=r.params[1]=~0u;});
    reject([](auto&s,auto&r){s.params[2]=r.params[2]=~0u;});
    reject([](auto&s,auto&r){s.arena[64]=r.shape[0]=~0u;});
    reject(none,std::numeric_limits<float>::infinity());
    reject(none,0,std::numeric_limits<float>::quiet_NaN());
    reject(none,1e30f);reject(none,15);reject(none,0,0,0);reject(none,0,0,7);reject(none,0,0,1,7);
    ps2::at1_scene_provenance::minimum_serial.store(2);reject(none);
    ps2::at1_scene_provenance::minimum_serial.store(1);
    for(float delta : {0.f,0.25f,1.f,2.f,4.f}){
        auto s=original;assert(translate_sprite(s,r,delta,delta,1,16,2));
        assert(s.params==original.params&&original.arena==a);
        for(unsigned i=0;i<a.size();++i)if(i<66||i>69)assert(s.arena[i]==a[i]);
        assert(std::bit_cast<float>(s.arena[68])==2+delta);++count;
        if(delta!=0){const auto before=s.arena;assert(!translate_sprite(s,r,delta,0,1,16,2));assert(s.arena==before);++count;}
    }
    namespace rr=ps2::scene_registry_revision;
    rr::configure(true);
    const auto before_registry=rr::snapshot(1);
    rr::written(rr::base+4,4);rr::written(rr::base+4,4); // remove then same-address reinsert
    assert(rr::snapshot(1).revision==before_registry.revision+2);
    assert(rr::snapshot(0).revision==1);
    rr::written(0x80000000u+rr::base+3,2); // alias and straddle
    assert(rr::snapshot(0).revision==2&&rr::snapshot(1).revision==4);
    rr::written(rr::base+120,16);assert(rr::snapshot(29).revision==1);
    rr::written(rr::base-8,16);assert(rr::snapshot(0).revision==3&&rr::snapshot(1).revision==5);
    const auto old_epoch=rr::snapshot(1);rr::configure(true);assert(rr::snapshot(1).epoch!=old_epoch.epoch);
    rr::configure(false);assert(rr::snapshot(1).epoch==0);
    using namespace ps2::gs::isolated_replay;
    Capture ca;ca.scratch_epoch=1;ca.serial_floor=ps2::at1_scene_provenance::minimum_serial.load();ca.table_unchanged=ca.actor_positions_restored=ca.origin_unchanged=true;ca.sprite_count=1;ca.transaction=1;ca.source_frame=10;ca.actors[0].source_address=0x100000;ca.actors[0].registry_revision={1,1};
    ca.sprites[0].actor_address=0x100000;ca.sprites[0].component_address=0x200000;
    Capture cb=ca;cb.transaction=2;cb.source_frame=11;
    auto first=r;first.source.identity={1,10,0,0x100000,0x200000,0};
    auto second=first;second.source.identity.transaction=2;second.source.identity.source_frame=11;
    second.source.serial=2;second.submission=8;second.shape[4]=f(6);
    ps2::at1_scene_capture::Pair pair;
    ps2::at1_scene_capture::configure(true);
    ca.serial_floor=cb.serial_floor=ps2::at1_scene_provenance::minimum_serial.load();
    ps2::at1_scene_capture::retain_completed(ca);
    assert(!ps2::at1_scene_capture::latest_pair(pair));
    ps2::at1_scene_capture::retain_completed(cb);
    assert(ps2::at1_scene_capture::latest_pair(pair));
    assert(pair.before.transaction==ca.transaction&&pair.after.transaction==cb.transaction);
    auto gap=cb;gap.transaction+=2;gap.source_frame+=2;
    ps2::at1_scene_capture::retain_completed(gap);
    assert(!ps2::at1_scene_capture::latest_pair(pair));
    ps2::at1_scene_capture::retain_completed(ca);
    ps2::at1_scene_capture::retain_completed(cb);
    assert(ps2::at1_scene_capture::latest_pair(pair));
    // Earlier exported values remain immutable when producer overwrites history.
    ps2::at1_scene_capture::retain_completed(gap);
    assert(pair.before.transaction==ca.transaction&&pair.after.transaction==cb.transaction);
    for(unsigned fault=0;fault<7;++fault){
        auto a=ca,b=cb;
        if(fault==0)++b.transaction;
        if(fault==1)++b.source_frame;
        if(fault==2)++b.scratch_epoch;
        if(fault==3)++b.serial_floor;
        if(fault==4)a.transaction=~std::uint64_t{};
        if(fault==5)a.source_frame=~std::uint64_t{};
        if(fault==6)a.scratch_epoch=b.scratch_epoch=0;
        ps2::at1_scene_capture::retain_completed(a);
        ps2::at1_scene_capture::retain_completed(b);
        auto frozen=pair;
        assert(!ps2::at1_scene_capture::latest_pair(pair));
        assert(pair.before.transaction==frozen.before.transaction&&pair.after.transaction==frozen.after.transaction);
    }
    ps2::at1_scene_capture::retain_completed(ca);
    ps2::at1_scene_capture::retain_completed(cb);
    auto floor=ps2::at1_scene_provenance::minimum_serial.load();
    ps2::at1_scene_provenance::minimum_serial.store(floor+1);
    assert(!ps2::at1_scene_capture::latest_pair(pair));
    ps2::at1_scene_provenance::minimum_serial.store(floor);
    assert(ps2::at1_scene_capture::latest_pair(pair));
    ps2::at1_scene_capture::configure(false);
    assert(!ps2::at1_scene_capture::latest_pair(pair));
    auto candidate=sprite_motion_candidate(ca,first,cb,second,0.5f);
    assert(candidate&&candidate->dx==2&&candidate->dy==0&&!candidate->presentation_safe);
    auto owned=original;assert(replay_sprite_candidate(owned,ca,first,cb,second,0.5f,1,16,2));
    assert(std::bit_cast<float>(owned.arena[68])==4);
    unsigned rejected=0;
    auto refuse=[&](auto mutate){auto a=ca,b=cb;auto x=first,y=second;mutate(a,x,b,y);
        auto o=original;assert(!replay_sprite_candidate(o,a,x,b,y,0.5f,1,16,2));
        assert(o.arena==original.arena);++rejected;};
    refuse([](auto&,auto&,auto&b,auto&){++b.actors[0].registry_revision.revision;});
    refuse([](auto&,auto&,auto&b,auto&){++b.actors[0].registry_revision.epoch;});
    refuse([](auto&,auto&,auto&b,auto&){++b.scratch_epoch;});
    refuse([](auto&,auto&,auto&b,auto&){++b.serial_floor;});
    refuse([](auto&a,auto&,auto&,auto&){a.actors[0].registry_revision={};});
    refuse([](auto&,auto&,auto&b,auto&){++b.source_frame;});
    refuse([](auto&,auto&,auto&b,auto&){++b.transaction;});
    refuse([](auto&,auto&,auto&b,auto&){b.origin_after[0]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.origin_before[0]=b.origin_after[0]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.table_unchanged=false;});
    refuse([](auto&,auto&,auto&b,auto&){b.actor_positions_restored=false;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprite_count=257;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[1]=b.sprites[0];b.sprite_count=2;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].transform[3]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].view_projection[0]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].view_projection[127]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].model_basis[47]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].projected_origin[8]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].projected_origin[15]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].local_vertices[3]=1;});
    refuse([](auto&,auto&,auto&b,auto&){b.sprites[0].scratch_offset=16;});
    refuse([](auto&,auto&,auto&b,auto&){b.actors[0].source_address=1;});
    refuse([](auto&,auto&,auto&,auto&y){y.queue_completed=false;});
    refuse([](auto&,auto&,auto&,auto&y){y.source.identity.actor_slot=30;});
    refuse([](auto&,auto&,auto&,auto&y){y.source.identity.transaction=3;});
    refuse([](auto&,auto&,auto&,auto&y){y.shape[8]=1;});
    refuse([](auto&,auto&,auto&,auto&y){y.setup[0]=1;});
    refuse([](auto&,auto&,auto&,auto&y){y.submission=7;});
    refuse([](auto&,auto&,auto&,auto&y){y.source.serial=1;});
    refuse([&](auto&,auto&,auto&,auto&y){y.shape[4]=f(std::numeric_limits<float>::infinity());});
    assert(!sprite_motion_candidate(ca,first,cb,second,-1));
    assert(!sprite_motion_candidate(ca,first,cb,second,std::numeric_limits<float>::quiet_NaN()));
    std::cout<<rejected<<" bound capture candidate refusals + owned midpoint PASS\n";
    std::cout<<count<<" owned translation acceptance/refusal cases PASS\n";
}
