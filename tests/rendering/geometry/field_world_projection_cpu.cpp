#include "../../fixtures/ram_probe.hpp"
#include "state_checkpoint.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_qmap_atlas.hpp"
#include "at1_field_pointer.hpp"
#include "at1_scene_lists.hpp"
#include "at1_room_objects_source.hpp"
#include <cassert>
#include <climits>
#include <cstdio>
#include <fstream>
#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t now(){return 0;}
bool floor_yield{};
bool preempt(Cpu &) {return std::exchange(floor_yield,false);}
void breakpoint(Cpu &,unsigned) {std::abort();}
void bad_entry(Cpu &,unsigned) {throw std::runtime_error("unexpected native continuation");}
void dispatch(Cpu &,unsigned,unsigned);
}
using namespace ps2;
namespace {
std::vector<scene_source::WorldDraw> field_draws;
std::vector<unsigned> material_calls;
bool ordinary_resources{};
unsigned suspend_callback{};
bool test_stage_callbacks{};
std::vector<unsigned> stage_order;
std::vector<unsigned> *stage_quad_sources{};
bool stage_panorama_author{};
void publish(unsigned descriptor,bool palette,unsigned bank=0) {
    static constexpr std::array<std::uint8_t,16> pixels{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    Cpu cpu{};
    const at1_tim2_transfer::Upload value{{descriptor,unsigned(palette),palette?bank:0},
        4,palette?1u:4u,palette?0u:0x13u,pixels};
    assert(at1_tim2_transfer::publish(cpu,0xade9c0,value));
}
void material(Cpu &c) {
    // Catalog proof exercises the actual native descriptor and quad
    // writers. Its only stub is texture loading; the edge certificate
    // consumes positions and descriptor ownership, not sampled texels.
    if(stage_panorama_author && c.pc==0x15b7f8) {
        at1_scene_lists::field_quad(c,c.pc,0);return;
    }
    if(stage_panorama_author && c.pc==0x10cb58) {c.pc=c.r[31].w[0];return;}
    if(stage_quad_sources && c.pc==0x15b7f8) {
        stage_quad_sources->push_back(c.r[6].w[0]);
        c.pc=c.r[31].w[0];
        return;
    }
    if(test_stage_callbacks && c.pc==at1_scene_lists::decor.callback) {
        stage_order.push_back(c.r[5].w[0]);
        st32(at1_scene_lists::stage_environment::stage_tint,0x80607080);
        c.pc=c.r[31].w[0];
        return;
    }
    assert(ordinary_resources && c.r[4].w[0]==0xade9c0);
    const auto target=c.pc;
    material_calls.push_back(target);
    if(target==0x10e194) {
        st32(0xc26534,c.r[5].w[0]);set32(c.r[5],0xc265d0);
    } else {
        assert(c.r[5].w[0]==19);
        constexpr unsigned descriptor=0xadeae0+320*19;
        if(target==0x10cbd4)publish(descriptor,false);
        else {
            assert(target==0x10cd80);
            publish(descriptor,true,ld16(descriptor+304));
            st16(descriptor+306,ld16(descriptor+304));
        }
    }
    c.pc=material_calls.size()==suspend_callback?0xfeed0000u:c.r[31].w[0];
}
bool capture_field(Cpu &,unsigned,const scene_source::WorldDraw &draw) {
    field_draws.push_back(draw);return true;
}
std::vector<std::shared_ptr<const scene_source::WorldDraw>> field_placements;
bool capture_placement(Cpu &,unsigned,const std::shared_ptr<const scene_source::WorldDraw> &instance,
                       const std::shared_ptr<const scene_source::Camera> &camera,bool) {
    field_placements.push_back(instance);
    auto draw=*instance;
    draw.frame=camera->sample;
    draw.source.camera=*camera;
    field_draws.push_back(std::move(draw));
    return true;
}

std::vector<unsigned> pending_registry_slots;
std::vector<std::vector<unsigned>> completed_registry_runs;

void seal_registry_run() {
    if(!pending_registry_slots.empty())
        completed_registry_runs.push_back(std::exchange(pending_registry_slots,{}));
}

void field_registry_item(Cpu &c,unsigned entry,unsigned depth) {
    assert(entry==132 && depth==1 && at1_qmap_atlas::local_placement_run);
    pending_registry_slots.push_back(c.r[5].w[0]);
    c.pc=c.r[5].w[0]==0x1830100 ? 0xfeed0000 : c.r[31].w[0];
}

void exercise_registry_run() {
    Cpu cpu{};
    at1_geometry::finish_world_placements.store(seal_registry_run);
    const auto item=[&](unsigned slot,unsigned depth=0) {
        set32(cpu.r[16],slot);
        const auto completed=at1_qmap_atlas::route_field_scene_item(cpu,depth,[&] {
            set32(cpu.r[31],0x1b02d8);
            if(depth>=kMaxDepth){cpu.pc=0x15f730;return false;}
            field_registry_item(cpu,132,depth+1);
            return cpu.pc==0x1b02d8;
        });
        assert(!at1_qmap_atlas::local_placement_run && cpu.r[31].w[0]==0x1b02d8);
        return completed;
    };
    assert(item(0x1810000));
    assert(item(0x1829f40));
    assert(completed_registry_runs.empty());
    assert(!item(0x1830100) && cpu.pc==0xfeed0000);
    assert((completed_registry_runs==std::vector<std::vector<unsigned>>{{0x1810000,0x1829f40,0x1830100}}));
    assert(item(0x1880000));
    floor_yield=true;
    assert(!at1_qmap_atlas::field_preempt([&]{return !preempt(cpu);}));
    assert((completed_registry_runs.back()==std::vector<unsigned>{0x1880000}));
    assert(item(0x1890000));
    assert(!item(0x1900000,kMaxDepth) && cpu.pc==0x15f730);
    assert((completed_registry_runs.back()==std::vector<unsigned>{0x1890000}));
    assert(item(0x1910000));
    at1_qmap_atlas::finish_qmap_run();
    assert((completed_registry_runs.back()==std::vector<unsigned>{0x1910000}));
    at1_geometry::finish_world_placements.store(nullptr);
}

std::vector<std::shared_ptr<const at1_geometry::WorldPlacementRoster>> stages_drawn;
unsigned stage_clamps{};

void exercise_town_panels() {
    using namespace at1_scene_lists;
    namespace env=stage_environment;
    using Edge=scene_source::PanoramaEdge;
    constexpr unsigned stack=0x1800000,base=stack+1024,sheet=base+2048,row=sheet+512;
    constexpr unsigned item=stack+decor_fan.frame,record=base+env::record_bytes,panel=sheet+48;
    const auto previous=ld32(env::town_sheets);
    st32(env::town_sheets,sheet);st32(base,sheet);st32(sheet,row);st16(sheet+12,5);
    st32(sheet+16,720);st32(sheet+20,512);
    st32(record,panel);st16(record+4,1);st8(record+352,4);st32(panel,row);
    st16(row+10,256);st16(row+12,128);st16(panel+6,384);
    st32(item-8,0x15ab60);st32(item+384,decor.resume);st32(item+416,env::town_return);
    const auto edge=[] {return env::edge(record+16,stack);};
    assert(edge()==Edge::left);
    st16(panel+4,200);assert(edge()==Edge::none); // interior layer
    st16(panel+4,462);assert(edge()==Edge::right);
    st16(panel+6,120);assert(edge()==Edge::none); // floating icon at the same margin
    st16(panel+12,5);st32(panel+16,256);st32(panel+20,392);assert(edge()==Edge::right);
    st32(item+416,0);assert(edge()==Edge::none);
    st32(item+416,env::town_return);st32(base,0);assert(edge()==Edge::none);
    st32(env::town_sheets,previous);
}

void exercise_stage_environment(unsigned context) {
    using namespace at1_scene_lists;
    namespace env=stage_environment;
    constexpr unsigned stage=0x1900000,source=0x1a00000,material=source+0x1000;
    constexpr unsigned panorama=stage+env::roster_offset;
    constexpr unsigned floor_list=stage+env::visual_floor_offset;
    constexpr unsigned decor_list=stage+env::decor_offset;
    constexpr unsigned slot=42,texture=0xadeae0+320*slot;
    const auto previous_camera=field_camera::cameras[0];
    const scene_source::Matrix tex{{{0,0,1,0},{1,0,1,0},{1,1,1,0},{0,1,1,0}}};
    st32(0x992a9c,0x159f38);st32(0x992aa0,0x159f38);
    st32(stage+env::source_globals+env::layer_count_offset,1);
    st32(stage+env::layer_depth_switch,std::bit_cast<unsigned>(120.f));
    st32(env::stage_tint,0x80706050);
    st16(texture+16,2);st16(texture+304,2);st16(texture+306,2);
    st64(texture+32,(0x13ull<<20)|(1ull<<55));
    publish(texture,false);publish(texture,true,2);
    const auto placement=[&](unsigned record,unsigned desc,float left) {
        st32(record,desc);st16(record+4,1);
        st32(desc,material);st16(desc+8,0);st16(desc+12,50);
        const scene_source::Matrix vertices{{{left,0,4,1},{left+8,0,4,1},{left+8,2,4,1},{left,2,4,1}}};
        const auto mesh=record+16;
        std::memcpy(PS2_RAM+mesh+176,vertices.data(),64);
        std::memcpy(PS2_RAM+mesh+16,tex.data(),64);
        st8(mesh+336,4);st8(mesh+337,left<0 ? 7u : 13u);st16(mesh+340,slot);
    };
    placement(panorama,source,-8);
    placement(panorama+env::record_bytes,source+48,0);
    placement(floor_list,source+0x200,-4);
    placement(decor_list,source+0x300,-2);
    st32(source+48+28,0x80656667);

    env::stage_lists.publish(stage);
    assert(env::layer_count(stage)==1 && std::bit_cast<float>(env::depth_switch(stage,0))==120.f);
    at1_geometry::world_placement_batch_submit.store(+[](Cpu&,unsigned,
        const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &draws,
        const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t sample) {
        assert(camera->sample==sample && scene_source::valid(*camera));
        if(test_stage_callbacks)stage_order.push_back(unsigned(draws->front()->resource&0xfffffffu)-32u);
        stages_drawn.push_back(draws);
        return true;
    });
    screen_source::submit_material.store(+[](Cpu&,const scene_source::WorldMaterial &material) {
        const auto &mode=material.values.contexts[0];
        assert(mode.fields==scene_source::WorldMaterialContext::clamp && mode.clamp_value==5);
        ++stage_clamps;
        return true;
    });
    st32(context+656,0);st32(context+660,0);
    auto draw_list=[&](unsigned roster,FieldList list,unsigned caller) {
        Cpu exec{};exec.budget=1000;
        set32(exec.r[4],context);set32(exec.r[5],roster);set32(exec.r[29],0x1d0000);set32(exec.r[31],caller);
        field_list(exec,list.entry,0,list);
        assert(exec.pc==caller && exec.r[29].w[0]==0x1d0000);
        return stages_drawn.back();
    };
    const auto first=draw_list(panorama,decor,0x1ddaac);
    assert(first->size()==2 &&
           (*first)[0]->panorama_edge==scene_source::PanoramaEdge::left &&
           (*first)[1]->panorama_edge==scene_source::PanoramaEdge::right &&
           (*first)[0]->tint==0x80706050 && (*first)[1]->tint==0x80656667 &&
           (*first)[0]->palette_source.row==7 && (*first)[1]->palette_source.row==13 &&
           ld32(0xc26534)==13);
    field_camera::cameras[0].camera.sample++;
    assert(draw_list(panorama,decor,0x1ddaac)==first && stage_clamps==1);
    // A literal tint matching this frame's fade must stay literal when
    // the next frame changes only the inherited tint.
    st32(env::stage_tint,0x80656667);
    const auto matching=draw_list(panorama,decor,0x1ddaac);
    assert(matching->front()->tint==matching->back()->tint);
    st32(env::stage_tint,0x80706040);
    const auto faded=draw_list(panorama,decor,0x1ddaac);
    assert((*faded)[0]->tint==0x80706040 && (*faded)[0]->geometry==(*first)[0]->geometry);
    assert((*faded)[1]->tint==0x80656667);
    assert(matching->front()->tint==0x80656667 && first->front()->tint==0x80706050);
    // The full-band certificate belongs to the source records, not the
    // first camera or the last strip alone. An edit to the left strip must
    // invalidate the independently retained right-edge continuation, and
    // restoring the shared edge must allow it again. Keep queued reads.
    const auto left_edge=panorama+192;
    st32(left_edge+16,std::bit_cast<unsigned>(-1.f));
    st32(left_edge+32,std::bit_cast<unsigned>(-1.f));
    const auto split_band=draw_list(panorama,decor,0x1ddaac);
    assert(split_band!=faded && split_band->size()==2 &&
           split_band->front()->panorama_edge==scene_source::PanoramaEdge::left &&
           split_band->back()->panorama_edge==scene_source::PanoramaEdge::none &&
           first->back()->panorama_edge==scene_source::PanoramaEdge::right);
    st32(left_edge+16,std::bit_cast<unsigned>(0.f));
    st32(left_edge+32,std::bit_cast<unsigned>(0.f));
    const auto continuous_band=draw_list(panorama,decor,0x1ddaac);
    assert(continuous_band!=split_band && continuous_band->back()->panorama_edge==scene_source::PanoramaEdge::right &&
           split_band->back()->panorama_edge==scene_source::PanoramaEdge::none);
    // A descriptor list sentinel is not part of any rendered mesh. Its
    // write must still invalidate the band certificate without modifying
    // any individual quad; clearing it restores the original certificate.
    st32(source+96,material);
    const auto unbounded_band=draw_list(panorama,decor,0x1ddaac);
    assert(unbounded_band!=continuous_band && unbounded_band->back()->panorama_edge==scene_source::PanoramaEdge::none &&
           unbounded_band->back()->geometry==continuous_band->back()->geometry);
    st32(source+96,0);
    assert(draw_list(panorama,decor,0x1ddaac)->back()->panorama_edge==scene_source::PanoramaEdge::right);
    assert(draw_list(panorama,backdrop,0x12fbd4)->front()->panorama_edge==scene_source::PanoramaEdge::none);
    // At the guest recursion limit the list has already unwound when the
    // fan runs. Suspend its palette call once more before the first draw.
    const auto resume_fan=[&](unsigned caller,bool break_band,unsigned mesh=panorama+env::record_bytes+16) {
        constexpr unsigned item=0x1d0000;
        Cpu exec{};set32(exec.r[29],item);set32(exec.r[31],0x15ab60);
        set32(exec.r[4],context);set32(exec.r[5],mesh);set32(exec.r[16],mesh-16);
        st64(item+384,decor.resume);st64(item+400+16,caller);
        const auto before=field_draws.size();
        render_field_direct(exec,decor_fan.entry,kMaxDepth,decor_fan);
        assert(exec.pc==0x10e194 && exec.r[31].w[0]==decor_fan.clut && field_draws.size()==before);
        if(break_band)st32(source+96,material);
        render_field_direct(exec,decor_fan.clut,0,decor_fan);
        assert(exec.pc==0x15ab60 && exec.r[29].w[0]==item && field_draws.size()==before+1);
        if(break_band)st32(source+96,0);
        field_draws.pop_back();
        return field_placements.back();
    };
    const auto right=resume_fan(0x1ddaac,false);
    assert(right->panorama_edge==scene_source::PanoramaEdge::right);
    assert(resume_fan(0x1ddaac,true)->panorama_edge==scene_source::PanoramaEdge::none);
    assert(resume_fan(0x1dd904,false)->panorama_edge==scene_source::PanoramaEdge::none);
    assert(resume_fan(0x1ddaac,false)->panorama_edge==right->panorama_edge);
    assert(draw_list(decor_list,decor,0x1dd904)->size()==1);
    st32(context+1152,1);
    const scene_source::Vector origin{1,2,3,1},normal{1,0,0,0};
    std::memcpy(PS2_RAM+context+1024,origin.data(),16);
    std::memcpy(PS2_RAM+context+1088,normal.data(),16);
    const auto visual_floor=draw_list(floor_list,at1_scene_lists::floor,0x1ddcc0);
    assert(visual_floor->front()->space==scene_source::WorldSpace::world &&
           visual_floor->front()->floor_plane_count==1 &&
           (visual_floor->front()->floor_planes[0]==scene_source::Vector{-1,0,0,1}));
    st32(context+1152,0);

    placement(decor_list+env::record_bytes,source+0x330,6);
    st16(source+0x330+12,10);
    placement(decor_list+2*env::record_bytes,source+0x360,14);
    env::stage_lists.publish(stage);
    test_stage_callbacks=true;
    const auto after_event=draw_list(decor_list,decor,0x1dd904);
    assert((stage_order==std::vector<unsigned>{decor_list,decor_list+env::record_bytes,
            decor_list+2*env::record_bytes}));
    assert(after_event->front()->tint==0x80607080);
    test_stage_callbacks=false;

    const geometry_fixture::Checkpoint checkpoint(env::source_state);
    env::stage_lists.retire(stage);
    Cpu after{};set32(after.r[4],context);
    assert(!env::submit(after,panorama,env::Role::panorama) && (*first)[0]->geometry->count==4);
    checkpoint.restore();
    const auto restored_layer=draw_list(panorama,decor,0x1ddaac);
    assert(restored_layer->size()==2 &&
           restored_layer->back()->panorama_edge==scene_source::PanoramaEdge::right);
    at1_geometry::world_resources.clear();
    assert(env::layer_count(stage)==1 && std::bit_cast<float>(env::depth_switch(stage,0))==120.f);
    const auto rebound=draw_list(panorama,decor,0x1ddaac);
    assert(rebound!=restored_layer && rebound->size()==2 && (*first)[0]->geometry->count==4);
    // A separate parallax layer can be a single full-height end panel.
    // A floating prop, a centred panel and a non-terminal list are not edges.
    constexpr auto side=panorama+env::layer_bytes, panel=source+0x600;
    placement(side,panel,-12);
    st16(panel+12,0);st32(panel+48,0);st32(side+env::record_bytes,0);
    st32(stage+env::source_globals+env::layer_count_offset,2);
    env::stage_lists.publish(stage);
    const auto side_edge=[&] {return resume_fan(0x1ddaac,false,side+16)->panorama_edge;};
    using Edge=scene_source::PanoramaEdge;
    assert(side_edge()==Edge::none);
    const auto side_quad=[&](float x) {
        const scene_source::Matrix corners{{{x,-12,4,1},{x+8,-12,4,1},{x+8,4,4,1},{x,4,4,1}}};
        std::memcpy(PS2_RAM+side+192,corners.data(),64);
        at1_geometry::world_resource_written(side+192,64);
    };
    side_quad(-12);assert(side_edge()==Edge::left);
    assert(resume_fan(0x1dd904,false,side+16)->panorama_edge==Edge::none);
    st32(panel+48,material);assert(side_edge()==Edge::none);
    st32(panel+48,0);side_quad(-4);assert(side_edge()==Edge::none);
    side_quad(2);assert(side_edge()==Edge::right);
    st32(stage+env::source_globals+env::layer_count_offset,1);
    // A fixed stage strip must carry the same certified cell as a room
    // placement, including when only the material row changes in RAM.
    st16(decor_list+4,2);st32(decor_list+env::record_bytes,0);
    constexpr auto strip=decor_list+16;
    st16(strip+144,slot);st8(strip+146,2);st8(strip+147,0);
    for(unsigned i=0;i<4;++i) {
        st32(strip+16+i*16,(8+(i&1)*4)*16);
        st32(strip+20+i*16,(12+(i>>1)*4)*16);
        const scene_source::Vector pos{float(i&1),float(i>>1),4,1};
        std::memcpy(PS2_RAM+strip+80+i*16,pos.data(),16);
    }
    const std::array<std::uint16_t,7> row{slot,8,12,11,15,4,4};
    std::memcpy(PS2_RAM+material,row.data(),sizeof row);
    env::stage_lists.publish(stage);
    const auto fixed=draw_list(decor_list,decor,0x1dd904);
    const std::array bounds{8,12,11,15};
    assert(fixed->front()->atlas_cell==bounds);
    // Material callbacks may resume the very same strip as an individual
    // draw. Its texture footprint must agree with the retained batch.
    const auto resume_strip=[&] {
        constexpr unsigned frame=0x1d0000;
        Cpu exec{};set32(exec.r[29],frame);st32(frame,context);st32(frame+4,0);
        set32(exec.r[decor_strip.data_reg],strip);set32(exec.r[decor_strip.display_reg],0xade9c0);
        render_field_direct(exec,decor_strip.palette,0,decor_strip);
        return field_placements.back();
    };
    const auto before_resumes=field_draws.size();
    const auto resumed=resume_strip();
    assert(resumed->atlas_cell==bounds);
    assert(resume_strip()==resumed);
    // The record can select another descriptor without rewriting the strip.
    // Its row, not the original descriptor's, must authorize atlas clamping.
    constexpr auto alternate=source+0x700,other_cell=material+60;
    const std::array<std::uint16_t,7> other_row{slot,16,12,19,15,4,4};
    std::memcpy(PS2_RAM+other_cell,other_row.data(),sizeof other_row);
    st32(alternate,other_cell);st16(alternate+12,50);st32(alternate+28,0x80602040);
    st32(decor_list,alternate);
    const auto switched=draw_list(decor_list,decor,0x1dd904);
    assert(!switched->front()->atlas_cell && switched->front()->tint==0x80602040);
    assert(switched->front()->geometry==fixed->front()->geometry);
    assert(!resume_strip()->atlas_cell && resumed->atlas_cell==bounds);
    st32(alternate,material);
    assert(draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell==bounds);
    assert(resume_strip()->atlas_cell==bounds && !switched->front()->atlas_cell);
    // Neither an event nor a different mesh layout can reuse the static run.
    st16(alternate+12,10);
    assert(!env::submit(after,decor_list,env::Role::decor));
    st16(alternate+12,50);
    assert(draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell==bounds);
    st16(decor_list+4,1);
    assert(!env::submit(after,decor_list,env::Role::decor) && !resume_strip()->atlas_cell);
    st16(decor_list+4,2);
    st32(decor_list,source+0x300);
    assert(draw_list(decor_list,decor,0x1dd904)->front()->tint==fixed->front()->tint);
    // Index and table changes alone must retire the old certificate.
    st16(source+0x300+8,1);
    assert(!draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell);
    assert(!resume_strip()->atlas_cell);
    std::memcpy(PS2_RAM+material+40,row.data(),sizeof row);
    st32(source+0x300,material+20);
    assert(draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell==bounds);
    assert(resume_strip()->atlas_cell==bounds);
    st16(material+40+12,3);
    assert(!draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell);
    assert(!resume_strip()->atlas_cell && resumed->atlas_cell==bounds);
    st32(source+0x300,material);st16(source+0x300+8,0);
    st16(material+12,3);
    assert(!draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell);
    st16(material+12,4);
    assert(draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell==bounds);
    st16(source+0x300+12,51);
    assert(!draw_list(decor_list,decor,0x1dd904)->front()->atlas_cell);
    assert(fixed->front()->atlas_cell==bounds && !resume_strip()->atlas_cell);
    field_draws.resize(before_resumes);
    env::retire_allocation(stage-2480);
    assert(!env::submit(after,panorama,env::Role::panorama));
    at1_geometry::world_placement_batch_submit.store(nullptr);
    screen_source::submit_material.store(nullptr);
    field_camera::cameras[0]=previous_camera;
}

#if __has_include("retail_battle_stage.inc")
#include "retail_battle_stage.inc"

void exercise_bound_battle_transition(unsigned stage) {
    namespace env=at1_scene_lists::stage_environment;
    constexpr unsigned owner_slot=0x863dd0,encounter=0x1a21000,stack=0x1d0000;
    const auto battle=stage-2480;
    st32(owner_slot,battle);
    st16(encounter+98,3);
    st16(stage+env::source_globals+25764,3);
    Cpu entry{};set32(entry.r[17],encounter);set32(entry.r[29],stack);
    std::vector<unsigned> calls;
    retail_battle_transition(entry,[&](Cpu &cpu,unsigned index,unsigned) {
        calls.push_back(index);
        const auto continuation=cpu.r[31].w[0];
        if(index==201)set32(cpu.r[2],ld32(owner_slot));
        else if(index==304) {
            auto load=cpu;
            retail_battle_stage_argument(load,[&](Cpu &author,unsigned arg,unsigned) {
                assert(arg==13 && author.r[4].w[0]==stage && author.r[5].w[0]==3);
                set32(author.r[22],author.r[4].w[0]);
                const auto frame=author.r[29].w[0]-400;
                set32(author.r[29],frame);
                st64(frame+376,author.r[31].w[0]);
                native_stage_publish(author);
            });
            assert(load.pc==0x1ce724);
        } else {
            assert(index==269 && cpu.r[31].w[0]==0x1cdb0c);
            auto upload=cpu;
            set32(upload.r[16],0x860000);
            retail_post_battle_stage_upload(upload,[](Cpu &source,unsigned arg,unsigned) {
                assert(arg==9 && source.r[4].w[0]==3);
                source.pc=source.r[31].w[0];
            });
            assert(upload.pc==0x1ce454);
        }
        cpu.pc=continuation;
    });
    assert((calls==std::vector<unsigned>{201,304,269}));
    Cpu draw{};set32(draw.r[17],stage);set32(draw.r[15],0x80000);
    const auto expected=retail_stage_layers(draw);
    assert(expected==1);
    set32(draw.r[15],0x80000);
    assert(native_stage_layers(draw)==expected);
    st32(stage+env::source_globals+env::layer_count_offset,0);
    set32(draw.r[15],0x80000);
    assert(native_stage_layers(draw)==expected);
    st32(stage+env::source_globals+env::layer_count_offset,expected);
}
#endif

void exercise_battle_decor(unsigned context,std::span<const std::uint8_t> elf) {
    using namespace at1_scene_lists;
    namespace env=stage_environment;
    constexpr unsigned stage=0x1b00000,decor_base=stage+env::decor_offset;
    constexpr unsigned shared_stage_row=0x88c4d0,author_capacity=300,retail_count=278;
    constexpr unsigned stack=0x1d0000;
    const auto author=[&](unsigned descriptors,std::span<const unsigned> images) {
        Cpu exec{};exec.budget=100000;
        set32(exec.r[4],decor_base);set32(exec.r[5],1);set32(exec.r[6],author_capacity);
        set32(exec.r[7],descriptors);set32(exec.r[8],-1);set32(exec.r[9],-1);
        set32(exec.r[29],stack);set32(exec.r[31],0x1dc6d0);
        std::vector<unsigned> calls;
        stage_quad_sources=&calls;
        author_fields(exec,0x159fc4,0);
        stage_quad_sources=nullptr;
        assert(exec.pc==0x1dc6d0 && exec.r[29].w[0]==stack);
        assert(std::ranges::equal(calls,images));
    };
    const auto render=[&](unsigned count) {
        stage_order.clear();test_stage_callbacks=true;
        Cpu exec{};exec.budget=100000;
        set32(exec.r[4],context);set32(exec.r[5],decor_base);
        set32(exec.r[29],stack);set32(exec.r[31],0x1dd904);
        field_list(exec,decor.entry,0,decor);
        test_stage_callbacks=false;
        assert(exec.pc==0x1dd904 && exec.r[29].w[0]==stack);
        assert(stage_order.size()==count);
        for(unsigned i=0;i<count;++i)assert(stage_order[i]==decor_base+i*env::record_bytes);
    };

    // At capacity the field author attempts one more quad and clears its
    // descriptor. The stage loader then writes metadata into the same word.
    constexpr unsigned image=0x1a20000,descriptors=image+20;
    for(unsigned i=0;i<=author_capacity;++i)st32(descriptors+i*48,image);
    author(descriptors,std::vector<unsigned>(author_capacity+1,image));
    constexpr unsigned layer=stage+160,floor_base=stage+0x67c90;
    constexpr unsigned layer_param=stage+47264,floor_enabled=stage+0x73490;
    constexpr unsigned decor_enabled=stage+0x88000+25664;
    assert(ld32(decor_enabled)==0);
    std::memcpy(PS2_RAM+layer,PS2_RAM+decor_base,128*env::record_bytes);
    std::memcpy(PS2_RAM+floor_base,PS2_RAM+decor_base,128*env::record_bytes);
    st32(stage+env::source_globals+env::layer_count_offset,1);
    st16(layer_param,25);st16(floor_enabled,1);st16(decor_enabled,1);
    env::stage_lists.publish(stage);
    assert(env::roster_end(layer)==layer_param && env::roster_end(floor_base)==floor_enabled &&
           env::roster_end(decor_base)==decor_enabled);
    render(author_capacity);
    env::stage_lists.retire(stage);
    assert(!env::roster_end(decor_base));

    if(elf.empty())return;
    constexpr unsigned retail_load_base=0x100000,retail_load_offset=0x1000;
    const auto retail_at=[&](unsigned address,unsigned count) {
        assert(address>=retail_load_base);
        return elf.subspan(address-retail_load_base+retail_load_offset,count);
    };
    const auto sources=load<unsigned>(retail_at(shared_stage_row+12,4).data());
    const auto source_bytes=retail_at(sources,48*(retail_count+1));
    std::memcpy(PS2_RAM+sources,source_bytes.data(),source_bytes.size());
    std::vector<unsigned> images;
    for(unsigned i=0;i<retail_count;++i) {
        const auto *descriptor=source_bytes.data()+48*i;
        const auto table=load<unsigned>(descriptor);
        const auto index=load<std::uint16_t>(descriptor+8);
        assert(table && index<0x8000 && load<std::uint16_t>(descriptor+12)==5);
        const auto row=table+20*index;
        const auto image_bytes=retail_at(row,20);
        std::memcpy(PS2_RAM+row,image_bytes.data(),image_bytes.size());
        images.push_back(row);
    }
    assert(load<unsigned>(source_bytes.data()+48*retail_count)==0);

    // Load the real shared battle decorations into the same allocation. The
    // old 300-entry list leaves valid stale descriptors beyond the new end.
    st32(stage+env::source_globals+env::layer_count_offset,0);
    st32(floor_base,0);
    author(sources,images);
#if __has_include("retail_battle_stage.inc")
    std::memcpy(PS2_RAM+layer,PS2_RAM+decor_base,env::record_bytes);
    st32(layer+env::record_bytes,0);
    st32(stage+env::source_globals+env::layer_count_offset,1);
    exercise_bound_battle_transition(stage);
#else
    env::stage_lists.publish(stage);
#endif
    render(retail_count);
    const geometry_fixture::Checkpoint checkpoint(env::source_state);
    env::stage_lists.retire(stage);
    assert(!env::roster_end(decor_base));
    checkpoint.restore();
    render(retail_count);
    constexpr unsigned battle=stage-2480;
    st32(battle-4,0x1b3c40|1);
#if __has_include("retail_battle_stage.inc")
    Cpu release{};set32(release.r[16],battle);
    native_stage_release(release);
#else
    env::retire_allocation(battle);
#endif
    assert(!env::roster_end(decor_base));
    std::puts("battle stage decor: 278 retail placements and full author capacity, ordered draws and lifetime PASS");
}

void exercise_retail_panorama_catalog(std::span<const std::uint8_t> elf) {
    if(elf.empty())return;
    using namespace at1_scene_lists;
    using Edge=scene_source::PanoramaEdge;
    namespace env=stage_environment;
    // The pinned 1DC27C/1DC34C stage loader selects 70 rows of 352 bytes;
    // +28 is the first panorama descriptor list. The original source tables
    // are the oracle, not manually selected scene names or test meshes.
    constexpr unsigned table=0x887bf0,stage=0x1b00000,base=stage+env::roster_offset;
    constexpr auto stack=0x1d0000u;
    const auto retail_at=[&](unsigned address,unsigned count) {
        assert(address>=0x100000u && std::uint64_t(address)-0xff000u+count<=elf.size());
        return elf.subspan(address-0xff000u,count);
    };
    struct Panel {int left,right,top,bottom;unsigned descriptor,image,slot;};
    const auto w=ld32(0xa77ce4);
    st32(0xa77ce4,std::bit_cast<unsigned>(1.f));
    unsigned pure=0,continuous=0,unordered=0,stacked=0,layered=0,lapped=0;
    for(unsigned i=0;i<70;++i) {
        const auto first=load<unsigned>(retail_at(table+i*352+28,4).data());
        if(!first)continue;
        std::vector<Panel> panels;
        bool pure_type50=true;
        for(unsigned j=0;j<=128;++j) {
            const auto descriptor=first+48*j;
            const auto *source=retail_at(descriptor,4).data();
            const auto images=load<unsigned>(source);
            if(!images)break;
            source=retail_at(descriptor,48).data();
            const auto index=load<std::int16_t>(source+8);
            if(j==128 || index<0 || load<std::uint16_t>(source+12)!=50) {pure_type50=false;break;}
            const auto image=images+20u*unsigned(index);
            const auto *row=retail_at(image,20).data();
            const auto left=int(std::int16_t(load<std::int16_t>(source+4)+load<std::int16_t>(row+16)));
            const auto top=int(std::int16_t(load<std::int16_t>(source+6)+load<std::int16_t>(row+18)));
            const auto width=int(load<std::int16_t>(row+10))*load<std::int32_t>(source+16);
            const auto height=int(load<std::int16_t>(row+12))*load<std::int32_t>(source+20);
            panels.push_back({left,left+width,top,top+height,descriptor,image,load<std::uint16_t>(row)});
        }
        if(!pure_type50 || panels.empty())continue;
        ++pure;
        const auto copy=[&](unsigned address,unsigned count) {
            const auto source=retail_at(address,count);
            std::memcpy(PS2_RAM+address,source.data(),count);
            at1_geometry::world_resource_written(address,count);
        };
        copy(first,unsigned(panels.size())*48+4);
        for(const auto &panel:panels) {
            copy(panel.image,20);
            const auto texture=0xadeaf0+panel.slot*320;
            st16(texture+2,8);st16(texture+4,8);
        }
        st32(stage+env::source_globals+env::layer_count_offset,1);
        st32(stage+env::visual_floor_offset,0);st32(stage+env::decor_offset,0);
        Cpu exec{};exec.budget=100000;
        set32(exec.r[4],base);set32(exec.r[5],1);set32(exec.r[6],128);
        set32(exec.r[7],first);set32(exec.r[8],-1);set32(exec.r[9],-1);
        set32(exec.r[29],stack);set32(exec.r[31],0x1dc374);
        stage_panorama_author=true;author_fields(exec,0x159fc4,0);stage_panorama_author=false;
        assert(exec.pc==0x1dc374 && exec.r[29].w[0]==stack);
        env::stage_lists.publish(stage);
        auto *roster=env::stage_lists.find(base);
        assert(roster && roster->placements.size()==panels.size());
        env::StageLists::refresh_panorama(*roster);
        // Independent source rectangles must occupy the same authored slots,
        // even when geometry order differs from display order.
        for(unsigned j=0;j<panels.size();++j) {
            const auto &p=panels[j];const auto &placement=roster->placements[j];
            assert(placement.record==base+j*env::record_bytes && placement.descriptor==p.descriptor);
            const auto xyz=placement.record+192;
            assert(std::bit_cast<float>(ld32(xyz))==float(p.left) &&
                   std::bit_cast<float>(ld32(xyz+16))==float(p.right) &&
                   std::bit_cast<float>(ld32(xyz+4))==float(p.top) &&
                   std::bit_cast<float>(ld32(xyz+36))==float(p.bottom));
        }
        auto sorted=panels;
        std::ranges::sort(sorted,[](const Panel &a,const Panel &b) {
            return std::tie(a.top,a.left)<std::tie(b.top,b.left);
        });
        const auto min_x=std::ranges::min(panels,{},&Panel::left).left;
        const auto max_x=std::ranges::max(panels,{},&Panel::right).right;
        const auto min_y=std::ranges::min(panels,{},&Panel::top).top;
        const auto max_y=std::ranges::max(panels,{},&Panel::bottom).bottom;
        // Independent source-space union proof: no overlap, every strip in
        // the same horizontal row, and exact area of the bounding rectangle.
        // Every row must admit two distinct edge owners.
        bool band=panels.size()>1;
        std::int64_t area=0;
        for(unsigned j=0;j<panels.size();++j) {
            const auto &p=panels[j];
            band=band && p.left<p.right && p.top<p.bottom && !(p.left==min_x && p.right==max_x);
            area+=std::int64_t(p.right-p.left)*(p.bottom-p.top);
            for(unsigned k=0;k<j;++k) {
                const auto &q=panels[k];
                if(p.top<q.bottom && q.top<p.bottom)
                    band=band && p.top==q.top && p.bottom==q.bottom &&
                         (p.right<=q.left || q.right<=p.left);
            }
        }
        band=band && area==std::int64_t(max_x-min_x)*(max_y-min_y);
        if(band) {
            ++continuous;
            const bool reordered=!std::ranges::equal(panels,sorted,{},&Panel::descriptor,&Panel::descriptor);
            const bool multiple_rows=sorted.front().top!=sorted.back().top;
            unordered+=reordered;stacked+=multiple_rows;
            const auto check=[&] {
                for(unsigned j=0;j<panels.size();++j)
                    assert(roster->placements[j].panorama==(panels[j].left==min_x ? Edge::left :
                          panels[j].right==max_x ? Edge::right : Edge::none));
            };
            const auto check_refusal=[&] {
                env::StageLists::refresh_panorama(*roster);
                assert(roster->placements.front().panorama==Edge::left);
                for(unsigned j=1;j<panels.size();++j)assert(roster->placements[j].panorama==Edge::none);
            };
            check();
            if(reordered || multiple_rows) {
                // The geometrically leftmost strip may be neither first nor
                // last in draw order. A gap must retire *all* old edge flags;
                // returning the authored corner must re-certify the band.
                const auto where=std::ranges::find(panels,sorted.front().descriptor,&Panel::descriptor);
                const auto corner=base+unsigned(where-panels.begin())*env::record_bytes+192+16;
                const auto right=ld32(corner);
                st32(corner,std::bit_cast<unsigned>(std::bit_cast<float>(right)-1.f));
                st32(corner+16,std::bit_cast<unsigned>(std::bit_cast<float>(right)-1.f));
                check_refusal();
                st32(corner,right);st32(corner+16,right);
                env::StageLists::refresh_panorama(*roster);check();
            }
            if(multiple_rows) {
                // Even if each row itself remains continuous, a vertical
                // gap or overlap disqualifies the complete rectangle.
                for(float offset : {-1.f,1.f}) {
                    std::vector<std::pair<unsigned,unsigned>> changed;
                    for(unsigned j=0;j<panels.size();++j)if(panels[j].top==min_y) {
                        const auto a=base+j*env::record_bytes+192;
                        for(auto corner:{a+36,a+52}) {
                            const auto y=ld32(corner);changed.emplace_back(corner,y);
                            st32(corner,std::bit_cast<unsigned>(std::bit_cast<float>(y)+offset));
                        }
                    }
                    check_refusal();
                    for(const auto &[corner,y]:changed)st32(corner,y);
                    env::StageLists::refresh_panorama(*roster);check();
                }
            }
        } else if(std::ranges::all_of(panels,[&](const Panel &p){
            return p.top==min_y && p.bottom==max_y && p.right-p.left==panels[0].right-panels[0].left;
        }) && panels.size()>2) {
            // Count coverage at every source column without relying on paint
            // order. Each joint has a separate interval of double coverage.
            unsigned joints=0,previous=0;
            for(int x=min_x;x<max_x;++x) {
                const auto n=std::ranges::count_if(panels,[&](const Panel &p){return p.left<=x && x<p.right;});
                assert(n==1 || n==2);
                joints+=n==2 && previous==1;
                previous=unsigned(n);
            }
            assert(previous==1 && joints+1==panels.size());
            const auto check=[&] {
                for(unsigned j=0;j<panels.size();++j) {
                    const auto &p=panels[j];
                    assert(roster->placements[j].panorama==(p.left==min_x ? Edge::left :
                           p.right==max_x ? Edge::right : Edge::none));
                }
            };
            check();
            // Move the entire second panel. A gap or a duplicate must
            // invalidate its neighbour's edge even if that panel is unchanged.
            const auto &p=sorted[1];
            const auto record=base+(p.descriptor-first)/48*env::record_bytes+192;
            const auto move=[&](int left) {
                for(unsigned v=0;v<4;++v) {
                    const auto x=left+((v==1 || v==2)?p.right-p.left:0);
                    st32(record+16*v,std::bit_cast<unsigned>(float(x)));
                }
                env::StageLists::refresh_panorama(*roster);
            };
            for(const auto x:{min_x,sorted[0].right+1}) {
                move(x);
                assert(roster->placements.front().panorama==Edge::left);
                for(unsigned j=1;j<panels.size();++j)assert(roster->placements[j].panorama==Edge::none);
                move(p.left);check();
            }
            ++lapped;
        } else if(std::ranges::all_of(panels,[&](const Panel &p){return p.top==min_y || p.bottom==max_y;}) &&
                  std::ranges::any_of(panels,[&](const Panel &p){return p.top==min_y && p.bottom<max_y;})) {
            // Two overlaid strips. Prove coverage independently by summing
            // widths in each disjoint row and locating the extreme panels.
            struct Row {int left=INT_MAX,right=INT_MIN,top=INT_MAX,bottom=INT_MIN,width=0;};
            std::array<Row,2> rows{};
            for(const auto &p:panels) {
                auto &row=rows[p.top!=min_y];
                row.left=std::min(row.left,p.left);row.right=std::max(row.right,p.right);
                row.top=std::min(row.top,p.top);row.bottom=std::max(row.bottom,p.bottom);
                row.width+=p.right-p.left;
            }
            const auto &[upper,lower]=rows;
            assert(upper.left<lower.left && lower.right<upper.right && lower.top<upper.bottom &&
                   upper.bottom<lower.bottom);
            for(unsigned j=0;j<panels.size();++j) {
                const auto &p=panels[j];
                const auto &row=rows[p.top!=min_y];
                assert(row.width==row.right-row.left && p.top==row.top && p.bottom==row.bottom);
                for(unsigned k=0;k<j;++k)if(panels[k].top==p.top)
                    assert(panels[k].right<=p.left || p.right<=panels[k].left);
                assert(roster->placements[j].panorama==(p.left==row.left ? Edge::left :
                       p.right==row.right ? Edge::right : Edge::none));
            }
            ++layered;
        } else {
            assert(roster->placements.front().panorama==Edge::left);
            for(unsigned j=1;j<panels.size();++j)
                assert(roster->placements[j].panorama==Edge::none);
        }
        env::stage_lists.retire(stage);
    }
    st32(0xa77ce4,w);
    assert(pure==33 && continuous==23 && unordered==3 && stacked==1 && layered==2 && lapped==2);
    std::puts("retail panorama catalog: 70 stage rows, 33 type-50 rosters, 23 complete tiled bands including 3 unordered and 1 multi-row, 2 layered, 2 lapped PASS");
}

void exercise_map_picture() {
    using namespace world_map_timing;
    using scene_source::Matrix;
    constexpr unsigned global=0xc26870,owner=0x1a0000,stack=0x170000;
    constexpr std::int64_t tick=1'000'000'000/60;
    const Matrix projection{{{256,0,0,0},{0,224,0,0},{2048,2048,0,1},{0,0,4096,0}}};
    scene_source::world_epoch.fetch_add(1);
    st32(owner_slot,owner);
    st32(graphics+requested_fields,2);
    Cpu c{};set32(c.r[16],global);set32(c.r[29],stack);
    st64(stack+24,0x151a60u);st64(stack+32,0x2cf968u);
    const auto publish=[&](float x) {
        const scene_source::Vector eye{x,32,-64,1};
        const Matrix view{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{-x,-32,64,1}}};
        const auto product=scene_camera::multiply(projection,view);
        std::memcpy(PS2_RAM+global,projection.data(),64);
        std::memcpy(PS2_RAM+global+64,view.data(),64);
        std::memcpy(PS2_RAM+global+192,product.data(),64);
        std::memcpy(PS2_RAM+global+400,eye.data(),16);
        field_camera::publish_map_model_camera(c);
        // Background collection can change P temporarily, but keeps V and P*V.
        st32(global,0);
        const auto *camera=field_camera::map_model_view(view,product);
        assert(camera && camera->view==view && camera->projection==projection);
        auto different=product;different[2][3]+=1;
        assert(!field_camera::map_model_view(view,different));
        assert(!field_camera::map_model_view(different,product));
        return field_camera::visual_snapshot(*camera);
    };
    const auto seal=[](std::int64_t now) {
        auto frame=field_camera::seal_visual_cameras(now,tick);
        assert(frame.count==1);
        return frame;
    };
    const auto sample=[](const auto &frame,const auto &draw,std::int64_t time) {
        visual_state::CameraSampler sampler;
        sampler.begin(frame.view(),time);
        std::vector<visual_state::CameraBinding> recording;
        visual_state::remember_camera(recording,*draw);
        sampler.bind_recording(recording,time);
        scene_source::Camera value;
        assert(sampler.sample(value,*draw,time));
        return value;
    };
    constexpr auto first=100*tick,second=first+2*tick+1;
    const auto a=publish(-12);
    const auto initial=seal(first);
    const auto b=publish(12);
    const auto moving=seal(second);
    const auto repeat=seal(second+tick);
    assert(repeat.view()[0].curve==moving.view()[0].curve);
    // Let EE run ahead: neither a sealed interval nor a prior hold may
    // change. The display also must not rewrite a physical read of b.
    const auto d=publish(36);
    const auto next=seal(second+2*tick+2);
    assert(sample(initial,a,second-1).eye[0]==-12);
    assert(sample(moving,b,second).eye[0]==-12);
    assert(b->camera->endpoint().eye[0]==12);
    for(int phase=0;phase<=8;++phase) {
        const auto time=second+phase*tick/4;
        const auto camera=sample(phase<4 ? moving : repeat,b,time);
        assert(std::abs(camera.eye[0]-(-12+phase*3))<1e-4f);
        assert(camera.view[3][0]==-camera.eye[0]);
    }
    assert(sample(next,d,second+2*tick+2).eye[0]==12);
    const auto skipped=publish(60);
    assert(sample(seal(second+6*tick),skipped,second+6*tick).eye[0]==60);
    field_camera::cut_map_model_camera();
    const auto again=publish(-20);
    assert(sample(seal(second+8*tick),again,second+8*tick).eye[0]==-20);
    assert(sample(moving,b,second+tick).eye[0]==0);
    const auto serial=field_camera::publication_serial;
    const auto original=ld32(global+192);
    std::memcpy(PS2_RAM+global,projection.data(),64);
    st32(global+192,original^1);
    field_camera::publish_map_model_camera(c);
    assert(field_camera::publication_serial==serial);
    assert(!field_camera::find_matrices(again->camera->endpoint().view,projection));
    st32(global+192,original);
    st32(graphics+requested_fields,1); // legacy checkpoint, no two-field interval
    field_camera::publish_map_model_camera(c);
    assert(field_camera::publication_serial==serial);
    st32(owner_slot,0);
    std::puts("map camera: both banks, immutable display intervals, endpoints, 8 substeps and cuts PASS");
}
}
namespace ps2 {void dispatch(Cpu &c,unsigned,unsigned) {material(c);}}
static void exercise_room_matrix_timeline() {
    constexpr unsigned context=0x168000,source=0x168800;
    scene_source::world_epoch.fetch_add(1);
    assert(field_camera::current_epoch());
    const scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    scene_source::Camera authored;
    authored.view=identity;authored.projection=identity;
    authored.axes={identity[0],identity[1],identity[2]};
    authored.eye=identity[3];authored.bias_zoom={0,0,1,0};
    assert(field_camera::publish_camera(context,source,authored,field_camera::CameraWrite::endpoint));
    const auto matrices=[&](const auto &view,const auto &projection) {
        std::memcpy(PS2_RAM+context+80,view.data(),sizeof view);
        std::memcpy(PS2_RAM+context+144,projection.data(),sizeof projection);
    };
    matrices(authored.view,authored.projection);
    const auto canonical=*field_camera::resolve_room_lease(context);
    const auto canonical_state=field_camera::visual_snapshot(*canonical);
    assert(*canonical==authored && canonical_state->camera_updates);

    std::array<std::shared_ptr<const scene_source::Camera>,5> layer;
    for(unsigned repeat=0;repeat<3;++repeat)for(unsigned i=0;i<layer.size();++i) {
        auto view=identity,projection=identity;
        view[3][1]=float(i);
        projection[3][0]=float(-2-64*int(i));
        matrices(view,projection);
        const auto lease=*field_camera::resolve_room_lease(context);
        assert(lease && lease->view==view && lease->projection==projection);
        if(repeat)assert(layer[i]==lease);
        else layer[i]=lease;
        const auto exact=field_camera::visual_snapshot(*lease);
        assert(exact->camera->endpoint()==*lease && !exact->camera_updates);
    }
    matrices(authored.view,authored.projection);
    assert(*field_camera::resolve_room_lease(context)==canonical &&
           *field_camera::resolve_lease(context)==canonical &&
           canonical_state->camera_updates->lease()->endpoint()==authored);
    const auto sealed=field_camera::seal_visual_cameras(authored.time.time_ns+1);
    visual_state::CameraSampler sampler;
    sampler.begin(sealed.view(),authored.time.time_ns+1);
    for(auto at=layer.rbegin();at!=layer.rend();++at) {
        scene_source::Camera sampled;
        assert(sampler.sample(sampled,*field_camera::visual_snapshot(**at),authored.time.time_ns+1) && sampled==**at);
    }
    scene_source::Camera sampled;
    assert(sampler.sample(sampled,*canonical_state,authored.time.time_ns+1) && sampled==authored);

    matrices(layer[0]->view,layer[0]->projection);
    scene_source::world_epoch.fetch_add(1);
    const auto replacement=*field_camera::resolve_room_lease(context);
    assert(replacement!=layer[0] && replacement->generation!=layer[0]->generation &&
           replacement->projection==layer[0]->projection);
}

int main(int argc,char **argv){
    exercise_registry_run();
    // Synthetic policy records keep the public fixture independent of private
    // assets. With AT1_ELF, compare every byte against the actual retail data.
    std::vector<std::uint8_t> elf;
    if(argc==2) {
        std::ifstream input(argv[1],std::ios::binary);
        assert(input.good());elf.assign(std::istreambuf_iterator<char>(input),{});
        assert(elf.size()>52);
    }
    using namespace at1_scene_lists::detail;
    for(unsigned i=0;i<field_policy_addresses.size();++i) {
        const auto address=field_policy_addresses[i];
        const auto &policy=i<2?field_strip_policy:field_fan_policy;
        if(!elf.empty()) {
            bool found=false;
            const auto offset=load<unsigned>(elf.data()+28);
            const auto stride=load<std::uint16_t>(elf.data()+42);
            const auto count=load<std::uint16_t>(elf.data()+44);
            for(unsigned n=0;n<count;++n) {
                const auto *header=elf.data()+offset+n*stride;
                const auto source=load<unsigned>(header+4),base=load<unsigned>(header+8),bytes=load<unsigned>(header+16);
                if(load<unsigned>(header)==1 && address>=base && std::uint64_t(address)+32<=std::uint64_t(base)+bytes) {
                    assert(std::uint64_t(source)+address-base+32<=elf.size());
                    assert(!std::memcmp(elf.data()+source+address-base,policy.data(),32));found=true;break;
                }
            }
            assert(found);
        }
        std::memcpy(g_ram+address,policy.data(),32);
    }
    if(!elf.empty())for(const auto span: {std::array{0x10d1ecu,0x1c8u},std::array{0x109f70u,0xf4u}}) {
        const auto first=span[0],bytes=span[1],offset=first-0xff000;
        assert(offset<=elf.size() && bytes<=elf.size()-offset);
        std::memcpy(g_ram+first,elf.data()+offset,bytes);
    }
    source_memory_revision::replace_ram(g_ram);
    for(unsigned context=0;context<2;++context) {
        assert(field_primitive(true,context)==(0x154u|(context<<9)));
        assert(field_primitive(false,context)==(0x55u|(context<<9)));
    }
    for(auto at:field_policy_addresses) {
        const auto original=ld64(at);st64(at,original^1);
        bool refused=false;try{(void)field_primitive(false,0);}catch(const std::runtime_error&){refused=true;}
        assert(refused);st64(at,original);assert(field_primitive(false,0)==0x55);
    }
    constexpr unsigned address=0x130000, source=0x140000, slot=0x150000;
    const scene_source::Matrix I{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const scene_source::Matrix P{{{2,0,0,0},{0,3,0,0},{2048,2048,0,1},{0,0,4096,0}}};
    auto O=I; O[3][0]=4;
    std::memcpy(PS2_RAM+address+16,O.data(),64);
    std::memcpy(PS2_RAM+address+80,I.data(),64);
    std::memcpy(PS2_RAM+address+144,P.data(),64);
    st32(slot+1344,address);
    field_camera::current_epoch();
    field_camera::cameras[0]={address,source,{.identity=(std::uint64_t(address)<<32)|source,.generation=1,.sample=22,.view=I,.projection=P}};
    Cpu c{};set32(c.r[16],slot);
    at1_qmap_atlas::prepare_field_world_camera(c);
    const auto *cam=field_camera::world_matrix(address);
    assert(cam && !std::memcmp(cam->data(),P.data(),64) && c.budget==-65);
    assert(std::memcmp(cam->data(),PS2_RAM+address+208,64)!=0);

    // Both retail callers execute the same pinned VF16..VF23 load block.
    // Check every CPU bit, including nonmatching argument layouts, ordinary
    // scratch memory and a publication with a stale +960.
    const auto compare_floor=[&](unsigned chart,unsigned model) {
        Cpu body{},candidate{};
        set32(body.r[16],model);set32(body.r[18],chart);
        for(unsigned i=0;i<32;++i)for(unsigned j=0;j<4;++j)
            body.vu0.vf[i].w[j]=0xea510000u+(i<<4)+j;
        body.r[15].d[1]=0xa533;body.budget=17;
        candidate=body;
        for(unsigned i=0;i<4;++i)ld128((model+16*i)&~15u,body.vu0.vf[16+i]);
        set32(body.r[15],chart+960);
        for(unsigned i=0;i<4;++i)ld128((body.r[15].w[0]+16*i)&~15u,body.vu0.vf[20+i]);
        field_camera::load_floor_basis(candidate);
        assert(!std::memcmp(&candidate,&body,sizeof body));
    };
    compare_floor(address,address+16);
    compare_floor(address,address+144);
    compare_floor(address+1,address+17);
    compare_floor(address,address+16);
    compare_floor(kScratchpadBase,kScratchpadBase+16);
    st32(address+960,0x80000000u);
    compare_floor(address,address+16);
    std::memcpy(PS2_RAM+address+960,P.data(),64);

    // The floor keeps authored local geometry resident. Pose and tint are
    // instance state, including when a yielding material callback resumes
    // from the serialized guest frame rather than a host-only pending map.
    constexpr unsigned record=0x170000,frame=0x180000;
    const scene_source::Matrix corners{{{-8,-2,4,1},{2,-2,4,1},{2,2,4,1},{-8,2,4,1}}};
    const scene_source::Matrix tex{{{0,0,1,0},{1,0,1,0},{1,1,1,0},{0,1,1,0}}};
    std::memcpy(PS2_RAM+record+176,corners.data(),64);
    std::memcpy(PS2_RAM+record+16,tex.data(),64);
    st8(record+336,4);
    for(unsigned lane=0;lane<4;++lane)st32(record+4*lane,128);
    Cpu floor{};set32(floor.r[16],address+16);set32(floor.r[18],address);
    set32(floor.r[29],frame);
    field_camera::load_floor_basis(floor);
    constexpr unsigned unrelated=0x1b02000;
    bool materialized=false;
    publish_ram_probe(unrelated,1,[&](std::uint8_t *out) { *out=0x63;materialized=true; });
    at1_scene_lists::detail::begin_floor_draw(floor,record,address);
    const auto first=at1_scene_lists::detail::floor_draw(floor,record);
    assert(!materialized);
    assert(ld8(unrelated)==0x63 && materialized);
    assert(first.geometry && first.geometry->count==4);
    for(unsigned vertex=0;vertex<4;++vertex) {
        assert(first.geometry->vertices[vertex].local==corners[vertex]);
        assert(first.geometry->vertices[vertex].uv[0]==tex[vertex][0]);
        assert(first.geometry->vertices[vertex].uv[1]==tex[vertex][1]);
    }
    // The source clipper admits dot(normal, origin - point) >= 0.
    // Send an oblique plane through the draw owner, then test the render
    // equation against points on both sides and on the plane itself.
    constexpr unsigned clip_frame=frame+1024,origins=clip_frame+1008,normals=clip_frame+1024;
    const scene_source::Vector clip_origin{2.f,3.f,5.f,1.f},clip_normal{-2.f,1.f,-1.f,1.f};
    std::memcpy(PS2_RAM+origins,clip_origin.data(),16);
    std::memcpy(PS2_RAM+normals,clip_normal.data(),16);
    auto clipped_floor=floor;
    set32(clipped_floor.r[29],clip_frame);set32(clipped_floor.r[30],normals);
    st32(clip_frame+832,origins);st32(clip_frame+836,1);
    at1_scene_lists::detail::begin_floor_draw(clipped_floor,record,address);
    const auto clipped=at1_scene_lists::detail::floor_draw(clipped_floor,record);
    assert(clipped.floor_plane_count==1);
    const auto &plane=clipped.floor_planes[0];
    const auto distance=[&](const scene_source::Vector &p) {
        return plane[0]*p[0]+plane[1]*p[1]+plane[2]*p[2]+plane[3];
    };
    assert(distance({4.f,4.f,7.f,1.f})==5.f);
    assert(distance(clip_origin)==0.f);
    assert(distance({0.f,2.f,3.f,1.f})==-5.f);

    const auto saved_model=first.model;
    field_camera::floor_pose={};
    st32(record,64); // changed tint never dirties the vertex resource
    const auto resumed=at1_scene_lists::detail::floor_draw(floor,record);
    assert(resumed.geometry==first.geometry && resumed.model==saved_model && resumed.tint!=first.tint);
    st32(record+176,std::bit_cast<unsigned>(-9.f));
    const auto changed=at1_scene_lists::detail::floor_draw(floor,record);
    assert(changed.geometry!=first.geometry && first.geometry->vertices[0].local[0]==-8.f);

    // The resident renderer receives the authored fan count. An unused
    // fourth corner cannot enter the triangle's local geometry.
    st32(record+176+3*16,0x7fc00000u);
    st8(record+336,3);
    const auto triangle=at1_scene_lists::detail::floor_draw(floor,record);
    assert(triangle.geometry && triangle.geometry->count==3 &&
           triangle.geometry->topology==scene_source::WorldTopology::fan);
    assert(triangle.geometry->vertices[0].local[0]==-9.f &&
           triangle.geometry->vertices[1].local==corners[1] &&
           triangle.geometry->vertices[2].local==corners[2] &&
           triangle.geometry->vertices[3].local[0]==0.f);

    // The complete floor/direct submission boundaries retain the authored
    // texture-manager descriptor and completed palette selection, even when
    // the same GS upload destinations and the requested bank change later.
    constexpr unsigned texture_slot=19,descriptor=0xadeae0+320*texture_slot;
    constexpr std::uint64_t tex0=0x211u|(2ull<<14)|(0x13ull<<20)|(5ull<<26)|(5ull<<30)|
        (0x1234ull<<37)|(2ull<<51)|(1ull<<55)|(3ull<<56);
    st16(descriptor+16,2);st16(descriptor+304,9);st16(descriptor+306,3);
    st64(descriptor+32,tex0);st32(0xc26534,11);
    st16(record+340,texture_slot);st8(record+338,0);
    at1_geometry::world_submit.store(capture_field);
    at1_geometry::world_placement_submit.store(capture_placement);
    const auto publish_floor=[&] {
        auto candidate=floor;set32(candidate.r[22],record);set32(candidate.r[21],0xade9c0);
        // Old cursors are unrelated source bytes. Unequal values must not
        // dispatch a flush or change the explicit native publication.
        st32(0xade9c0,0xdead0000);st32(0xade9c4,0xbeef0000);
        at1_scene_lists::render_field_polygon(candidate,0x157bc0,0);
    };
    publish_floor();
    assert(field_draws.size()==1 && field_draws.back().geometry==triangle.geometry);
    const auto initial=field_draws.back();
    assert((initial.image_source==scene_source::ImageSource{descriptor,0,0}));
    assert((initial.palette_source.image==scene_source::ImageSource{descriptor,1,3}));
    assert(initial.palette_source.row==11 && initial.palette_source.first==48 && initial.palette_source.count==256);
    assert(initial.palette_source.order==scene_source::PaletteSource::Order::linear && *initial.tex0==tex0);
    const auto moved_tex0=tex0^(0x1a5u|(0x61ull<<37));
    st64(descriptor+32,moved_tex0);st16(descriptor+304,99);st16(descriptor+306,8);st32(0xc26534,29);
    publish_floor();
    assert(field_draws.back().image_source==initial.image_source && field_draws.back().geometry==initial.geometry);
    assert(field_draws.back().palette_source.image.bank==8 && field_draws.back().palette_source.row==29);
    assert(initial.palette_source.image.bank==3 && initial.palette_source.row==11 && *initial.tex0==tex0);

    constexpr unsigned strip_record=0x174000,direct_frame=0x190000;
    std::memcpy(PS2_RAM+strip_record+80,corners.data(),64);
    for(unsigned i=0;i<4;++i) {
        st32(strip_record+16+16*i,i*16);st32(strip_record+20+16*i,i*32);st32(strip_record+4*i,128);
    }
    st16(strip_record+144,texture_slot);st8(strip_record+147,0);
    const auto camera_sample=field_camera::cameras[0].camera.sample;
    for(const auto flow:{at1_scene_lists::decor_fan,at1_scene_lists::backdrop_fan,
                        at1_scene_lists::decor_strip,at1_scene_lists::backdrop_strip}) {
        Cpu direct{};set32(direct.r[29],direct_frame);st32(direct_frame,address);st32(direct_frame+4,0);
        set32(direct.r[flow.data_reg],flow.fixed ? strip_record : record);
        set32(direct.r[flow.display_reg],0xade9c0);
        at1_scene_lists::render_field_direct(direct,flow.palette,0,flow);
        const auto first=field_draws.back();
        const auto first_placement=field_placements.back();
        assert(first.image_source==initial.image_source && first.palette_source.image.bank==8 && first.palette_source.row==29);
        assert(first.prim==(flow.fixed?0x154u:0x55u));
        field_camera::cameras[0].camera.sample++;
        set32(direct.r[29],direct_frame);set32(direct.r[flow.data_reg],flow.fixed ? strip_record : record);
        set32(direct.r[flow.display_reg],0xade9c0);
        at1_scene_lists::render_field_direct(direct,flow.palette,0,flow);
        const auto &next=field_draws.back();
        assert(next.image_source==first.image_source && next.palette_source==first.palette_source &&
               next.geometry==first.geometry && next.frame!=first.frame);
        assert(field_placements.back()==first_placement && first_placement->frame!=next.frame);
    }
    assert(field_draws.size()==10);
    field_camera::cameras[0].camera.sample=camera_sample;

    // Exercise the real continuing placement owner with exact writes to
    // different inputs and a release/reuse of the same mesh address.
    const auto direct_draw=[&](unsigned source_record) {
        const auto flow=at1_scene_lists::decor_fan;
        Cpu direct{};set32(direct.r[29],direct_frame);st32(direct_frame,address);st32(direct_frame+4,0);
        set32(direct.r[flow.data_reg],source_record);set32(direct.r[flow.display_reg],0xade9c0);
        at1_scene_lists::render_field_direct(direct,flow.palette,0,flow);
        assert(direct.r[5].w[0]==ld16(source_record+340));
        return field_placements.back();
    };
    const auto settled=direct_draw(record);
    const auto tint_word=ld32(record),model_word=ld32(address+16);
    const auto color_word=ld16(descriptor+306);
    const auto row_word=ld32(0xc26534);
    const auto unused_basis=ld32(address+336);
    st32(address+336,unused_basis^1); // World-space placements use the model, not the billboard basis.
    assert(direct_draw(record)==settled);
    st32(address+336,unused_basis);
    st32(record,tint_word^16);
    const auto tinted=direct_draw(record);
    assert(tinted!=settled && tinted->tint==(settled->tint^16) && tinted->geometry==settled->geometry);
    st32(address+16,std::bit_cast<unsigned>(-2.f));
    const auto moved=direct_draw(record);
    assert(moved!=tinted && moved->model[0][0]==-2.f && moved->geometry==tinted->geometry);
    st32(address+16,std::bit_cast<unsigned>(-2.f)); // A retail writer may repeat the same value.
    assert(direct_draw(record)==moved);

    st16(descriptor+306,13);
    const auto recolored=direct_draw(record);
    assert(recolored->palette_source.image.bank==13 && moved->palette_source.image.bank==color_word);
    st32(0xc26534,27);
    const auto reselected=direct_draw(record);
    assert(reselected->palette_source.row==27 && recolored->palette_source.row==row_word);
    st64(descriptor+32,moved_tex0^(1ull<<56));
    const auto sampled=direct_draw(record);
    assert(*sampled->tex0==(moved_tex0^(1ull<<56)) && *reselected->tex0==moved_tex0);

    const auto corner_word=ld32(record+176);
    st32(record+176,std::bit_cast<unsigned>(-6.f));
    const auto remodeled=direct_draw(record);
    assert(remodeled->geometry!=sampled->geometry &&
        remodeled->geometry->vertices[0].local[0]==-6.f && sampled->geometry->vertices[0].local[0]==-9.f);
    at1_geometry::world_resources.release(record,352);
    const auto reused=direct_draw(record);
    assert(reused->lifetime!=remodeled->lifetime && reused->instance==remodeled->instance &&
           reused->geometry->vertices[0].local==remodeled->geometry->vertices[0].local);
    st32(record+176,corner_word);
    st32(record,tint_word);st32(address+16,model_word);
    st16(descriptor+306,color_word);st32(0xc26534,row_word);st64(descriptor+32,moved_tex0);
    field_draws.resize(10);

    // Every ordinary field author uses successful native publications. Poison
    // both retired placement words in either direction and suspend each real
    // material callback: the bank commit and image owner remain unchanged.
    constexpr unsigned ready_stack=0x1d0000,ready_return=0x12345678;
    st32(address,0xade9c0);ordinary_resources=true;
    auto ready_basis=floor;set32(ready_basis.r[16],address+16);set32(ready_basis.r[18],address);
    field_camera::load_floor_basis(ready_basis);
    at1_tim2_transfer::submit.store(+[](Cpu&,unsigned,const at1_tim2_transfer::Upload &value){return value.valid();});
    const std::array flows{at1_scene_lists::decor_fan,at1_scene_lists::backdrop_fan,
                          at1_scene_lists::decor_strip,at1_scene_lists::backdrop_strip};
    for(unsigned author=0;author<5;++author)for(bool image_ready:{false,true})
    for(bool palette_ready:{false,true})for(bool changed_bank:{false,true})
    for(unsigned retired_word:{0u,0xffffffffu}) {
        const auto expected_callbacks=1+unsigned(!image_ready)+unsigned(!palette_ready || changed_bank);
        for(unsigned suspend=0;suspend<=expected_callbacks;++suspend) {
            st32(descriptor,retired_word);st32(descriptor+4,retired_word);
            st16(descriptor+16,2);st16(descriptor+304,1);st16(descriptor+306,changed_bank?2:1);
            st16(record+340,texture_slot);st16(strip_record+144,texture_slot);
            st8(record+337,7);st8(strip_record+146,7);
            st8(record+338,0);st8(strip_record+147,0);
            at1_tim2_transfer::invalidate(descriptor);
            if(image_ready)publish(descriptor,false);
            if(palette_ready)publish(descriptor,true,1);
            material_calls.clear();suspend_callback=suspend;
            Cpu candidate{};set32(candidate.r[29],ready_stack);set32(candidate.r[31],ready_return);
            set32(candidate.r[4],address);set32(candidate.r[5],author && flows[author-1].fixed?strip_record:record);
            const auto render=[&](unsigned pc) {
                if(author)at1_scene_lists::render_field_direct(candidate,pc,0,flows[author-1]);
                else at1_scene_lists::render_field_polygon(candidate,pc,0);
            };
            const auto before=field_draws.size();render(author?flows[author-1].entry:0x157960);
            if(candidate.pc==0xfeed0000u) {
                assert(field_draws.size()==before);suspend_callback=0;render(candidate.r[31].w[0]);
            }
            assert(candidate.pc==ready_return && candidate.r[29].w[0]==ready_stack && field_draws.size()==before+1);
            assert(material_calls.size()==expected_callbacks && material_calls.front()==0x10e194);
            assert(std::ranges::count(material_calls,0x10cbd4u)==!image_ready);
            assert(std::ranges::count(material_calls,0x10cd80u)==(!palette_ready || changed_bank));
            assert(at1_texture_manager::image_ready(descriptor) && at1_texture_manager::palette_ready(descriptor));
            assert(ld16(descriptor+306)==1 && field_draws.back().palette_source.image.bank==1);
            assert(field_draws.back().palette_source.row==7 && field_draws.back().image_source==initial.image_source);
            assert(ld32(descriptor)==retired_word && ld32(descriptor+4)==retired_word);
        }
    }
    field_draws.resize(10);ordinary_resources=false;suspend_callback=0;
    exercise_town_panels();
    exercise_stage_environment(address);
    exercise_battle_decor(address,elf);
    exercise_retail_panorama_catalog(elf);

    // The full entry paths must select a captured surface before consulting
    // any ordinary image descriptor. dispatch() rejects every ordinary resource
    // callback; the deliberately poisoned slot cannot provide an image.
    namespace resources=::at1::surface_resources;
    namespace display_resources=::at1::display_resources;
    constexpr std::uint64_t capture_object=(std::uint64_t{0x182cb8}<<32)|0x1880000;
    constexpr unsigned entry_stack=0x1d0000,return_pc=0x12345678;
    std::memset(PS2_RAM+0xadeae0+320*4,0xff,320);st32(address,0xade9c0);
    st16(record+340,4);st16(strip_record+144,4);
    auto basis=floor;set32(basis.r[16],address+16);set32(basis.r[18],address);
    field_camera::load_floor_basis(basis);
    for(unsigned width:{256u,512u})for(unsigned context:{0u,1u}) {
        const auto lease=resources::create(capture_object,scene_source::world_epoch.load(),
            {width,256,display_resources::ColorFormat::rgba5551,display_resources::DepthFormat::unsigned32});
        at1_surface_source::select_texture(lease);
        st8(record+338,context);st8(strip_record+147,context);
        const auto check_capture=[&](const Cpu &cpu) {
            assert(cpu.pc==return_pc && cpu.r[29].w[0]==entry_stack);
            const auto &draw=field_draws.back();assert(scene_source::valid(draw));
            assert(draw.material && draw.material->surface_source==lease->color.value &&
                   draw.material->surface_lease==lease && !draw.tex0 && !draw.image_source && !draw.palette_source);
            const auto policy=(10ull<<20)|(std::uint64_t(width==256?8:9)<<26)|(8ull<<30)|(1ull<<34);
            assert(draw.material->values.contexts[context].texture_value==policy &&
                   draw.material->values.contexts[context].replaces_image &&
                   !draw.material->values.contexts[context^1].fields);
        };
        Cpu polygon{};set32(polygon.r[29],entry_stack);set32(polygon.r[31],return_pc);
        set32(polygon.r[4],address);set32(polygon.r[5],record);
        at1_scene_lists::render_field_polygon(polygon,0x157960,0);check_capture(polygon);
        const auto material=field_draws.back().material;
        for(const auto flow:{at1_scene_lists::decor_fan,at1_scene_lists::backdrop_fan,
                            at1_scene_lists::decor_strip,at1_scene_lists::backdrop_strip}) {
            Cpu direct{};set32(direct.r[29],entry_stack);set32(direct.r[31],return_pc);
            set32(direct.r[4],address);set32(direct.r[5],flow.fixed?strip_record:record);
            at1_scene_lists::render_field_direct(direct,flow.entry,0,flow);check_capture(direct);
            assert(field_draws.back().material==material);
        }
    }
    assert(field_draws.size()==30);
    if(!elf.empty()) {
        const auto display=at1_display_source::owner.initialize(0xade9c0,scene_source::world_epoch.load(),
            {640,448,display_resources::ColorFormat::rgb8,display_resources::DepthFormat::unsigned16},
            {640,448,true,false});
        const auto capture=at1_surface_source::snapshot();
        for(unsigned counter:{0u,1u})for(unsigned index:{2u,3u})for(unsigned context:{0u,1u}) {
            at1_display_source::owner.bind_texture_color(0,counter^1u);
            at1_display_source::owner.bind_texture_color(1,counter);
            std::memset(PS2_RAM+0xadeae0+320*index,0xff,320);
            st16(record+340,index);st16(strip_record+144,index);
            st8(record+338,context);st8(strip_record+147,context);
            const auto check_display=[&](const Cpu &cpu) {
                assert(cpu.pc==return_pc && cpu.r[29].w[0]==entry_stack);
                const auto &draw=field_draws.back();assert(scene_source::valid(draw));
                assert(draw.material && draw.material->surface_source==display->colors[counter^(index==2)].value &&
                       draw.material->surface_lease==display && !draw.tex0 && !draw.image_source && !draw.palette_source);
                assert(draw.material->values.contexts[context].texture_value==((1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34)));
                assert(at1_surface_source::snapshot().surface==capture.surface);
            };
            Cpu polygon{};set32(polygon.r[29],entry_stack);set32(polygon.r[31],return_pc);
            set32(polygon.r[4],address);set32(polygon.r[5],record);
            at1_scene_lists::render_field_polygon(polygon,0x157960,0);check_display(polygon);
            for(const auto flow:{at1_scene_lists::decor_fan,at1_scene_lists::backdrop_fan,
                                at1_scene_lists::decor_strip,at1_scene_lists::backdrop_strip}) {
                Cpu direct{};set32(direct.r[29],entry_stack);set32(direct.r[31],return_pc);
                set32(direct.r[4],address);set32(direct.r[5],flow.fixed?strip_record:record);
                at1_scene_lists::render_field_direct(direct,flow.entry,0,flow);check_display(direct);
            }
        }
        assert(field_draws.size()==70);
    }
    const auto completed=field_draws.size();
    at1_surface_source::clear();
    st16(record+340,4);st16(strip_record+144,4);
    Cpu missing{};set32(missing.r[29],entry_stack);set32(missing.r[31],return_pc);
    set32(missing.r[4],address);set32(missing.r[5],record);
    bool missing_owner=false;
    try {at1_scene_lists::render_field_direct(missing,at1_scene_lists::decor_fan.entry,0,at1_scene_lists::decor_fan);}
    catch(const std::runtime_error &) {missing_owner=true;}
    assert(missing_owner && field_draws.size()==completed);
    const auto restored_surface=resources::create(capture_object,scene_source::world_epoch.load(),
        {256,256,display_resources::ColorFormat::rgba5551,display_resources::DepthFormat::unsigned32});
    at1_surface_source::select_texture(restored_surface);
    set32(missing.r[29],entry_stack);set32(missing.r[31],return_pc);
    set32(missing.r[4],address);set32(missing.r[5],record);
    at1_scene_lists::render_field_direct(missing,at1_scene_lists::decor_fan.entry,0,at1_scene_lists::decor_fan);
    assert(field_draws.size()==completed+1 &&
        field_draws.back().material->surface_source==restored_surface->color.value);
    for(const auto &[flow,pc]:std::array{
            std::pair{at1_scene_lists::decor_fan,0x157450u},
            std::pair{at1_scene_lists::backdrop_fan,0x15779cu},
            std::pair{at1_scene_lists::decor_strip,0x155f70u},
            std::pair{at1_scene_lists::backdrop_strip,0x156294u}}) {
        Cpu retired{};const auto before=retired;bool refused=false;
        try {at1_scene_lists::render_field_direct(retired,pc,0,flow);}
        catch(const std::runtime_error &) {refused=true;}
        assert(refused && !std::memcmp(&before,&retired,sizeof retired));
    }
    Cpu retired{};const auto before_retired=retired;bool refused_residency=false;
    try {at1_scene_lists::render_field_polygon(retired,0x157b60,0);}
    catch(const std::runtime_error &) {refused_residency=true;}
    assert(refused_residency && !std::memcmp(&before_retired,&retired,sizeof retired));
    at1_geometry::world_submit.store(nullptr);at1_geometry::world_material.store(nullptr);
    at1_geometry::world_placement_submit.store(nullptr);

    using namespace at1_field_pointer;
    constexpr unsigned stack=0x160000;
    set32(c.r[29],stack);
    st32(stack+32,draw_done_pc);
    st32(camera_slot,address);
    const auto ram=Ram{PS2_RAM,kRamSize};
    CameraSample raw{}, qualified{};
    assert(camera_capture(c,ram,raw) && camera_capture(c,ram,qualified,cam));
    assert(raw.camera==address && raw.matrix==qualified.matrix);

    st32(address+208,0);
    assert(field_camera::world_matrix(address)==cam);
    st32(address+960,0);
    assert(!field_camera::world_matrix(address));
    field_camera::cameras[0].camera.sample++;
    std::memcpy(PS2_RAM+address+960,P.data(),64);
    assert(!field_camera::world_matrix(address));
    at1_qmap_atlas::prepare_field_world_camera(c);
    assert(field_camera::world_matrix(address)==cam);
    field_camera::cut(source);assert(!field_camera::world_matrix(address));

    // The selector observes +960 before the first draw in this room. A new
    // matrix-only context must already have the same camera as that draw.
    {
        constexpr unsigned new_context=0x160800;
        st32(slot+1344,new_context);
        std::memcpy(PS2_RAM+new_context+80,I.data(),64);
        std::memcpy(PS2_RAM+new_context+144,P.data(),64);
        Cpu producer{};set32(producer.r[16],slot);
        assert(!field_camera::find(new_context));
        at1_qmap_atlas::prepare_field_world_camera(producer);
        const auto *first=field_camera::find(new_context);
        assert(first && field_camera::world_matrix(new_context));
        const auto first_generation=first->generation;
        assert(field_camera::resolve(new_context)==first);
        auto moved=I;moved[3][0]=2;
        std::memcpy(PS2_RAM+new_context+80,moved.data(),64);
        at1_qmap_atlas::prepare_field_world_camera(producer);
        const auto *next=field_camera::find(new_context);
        assert(next && next->generation!=first_generation && next->view==moved);
        assert(field_camera::world_matrix(new_context) && field_camera::resolve(new_context)==next);
        st32(slot+1344,address);
    }

    at1_geometry::world_placement_submit.store(capture_placement);
    st16(record+340,texture_slot);
    const auto before_replacement=direct_draw(record);
    scene_source::world_epoch.fetch_add(1);
    source_memory_revision::replace_ram(PS2_RAM);
    const auto after_replacement=direct_draw(record);
    assert(after_replacement->lifetime!=before_replacement->lifetime &&
           after_replacement->instance==before_replacement->instance &&
           after_replacement->image_source==before_replacement->image_source);
    at1_geometry::world_placement_submit.store(nullptr);
    exercise_map_picture();
    exercise_room_matrix_timeline();
    puts("typed world matrix matches original composer; per-object basis, stale sample, watcher and cut guards pass");
}
