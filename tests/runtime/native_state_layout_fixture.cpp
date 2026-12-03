// CPU-only exact machine_state/caption policy + production Stream/Session.
// Later subsystems and unrelated cold-boot policies are controlled boundaries.
// No game boot, AOT, graphics, device, input, original saves, or package writes.
#include "at1_native_resources.hpp"
#include "at1_display_source.hpp"
#include "at1_geometry.hpp"
#include "at1_hip_textures.hpp"
#include "at1_actor_projection.hpp"
#include "at1_battle_targets_source.hpp"
#include "at1_card_service.hpp"
#include "at1_field_collision.hpp"
#include "at1_field_rooms.hpp"
#include "at1_game_cadence.hpp"
#include "at1_hse_timeline.hpp"
#include "at1_model_collection.hpp"
#include "at1_room_objects_source.hpp"
#include "at1_scene_registry.hpp"
#include "iop/sio2.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <atomic>
#include <cstdio>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string_view>

static void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
namespace ps2 {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected slow byte read"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected slow halfword read"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("unexpected slow byte write"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("unexpected slow halfword write"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected slow doubleword read"); }
void slow_ld128(std::uint32_t,Reg128 &) { throw std::runtime_error("unexpected slow quadword read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected slow read"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("unexpected slow write"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected decoder preemption"); }
struct Policy {
    std::uint32_t timeline{};
    bool active{};
    void cancel() { active=false; }
    bool state_requires_cold_boot() { return active; }
    bool enabled() { return active; }
    void reset_timeline(std::uint32_t generation) { check(generation>timeline,"timeline reused"); timeline=generation; }
};
namespace at1_desktop_pointer { Policy &session() { static Policy s; return s; } }
namespace at1_fastboot { Policy &session() { static Policy s; return s; } }
namespace at1_widescreen { Policy &session() { static Policy s; return s; } }
namespace at1_text { bool cold_boot_required{}; bool state_requires_cold_boot() { return cold_boot_required; } }
unsigned input_resets{}, archive_audio_resets{};
void reset_native_input() { ++input_resets; }
// Capture and packet lifetimes need no renderer here. The dispatch invalidation
// is observable: a load must discard any matched code window before replacing RAM.
namespace at1_scene_capture { void retire_for_guest_reset(bool) {} }
namespace at1_event_vm {
void reset() {}
void state(ps2::state::Stream &s) { s.tag("event-vm"); s.count(0); }
}
namespace at1_mono_audio {
void reset() { ++archive_audio_resets; }
void source_state(ps2::state::Stream &s) { s.tag("afs-audio"); }
}
namespace at1_sequence_source {
void reset() {}
void source_state(ps2::state::Stream &s) { s.tag("game-sampled-sequences"); }
}
namespace at1_archive_io {
void reset() {}
void source_state(ps2::state::Stream &s) { s.tag("rpk-read"); bool active=false; s.pod(active); }
}
namespace at1_movie_file {
void reset() {}
void source_state(ps2::state::Stream &s) { s.tag("movie-io"); }
}
namespace iop::sio2 {
[[noreturn]] void unexpected_card_io() { throw std::runtime_error("unexpected mounted card access"); }
card::Result card_capacity() { unexpected_card_io(); }
card::Result list_card_files(std::string_view, std::size_t, std::span<card::Entry>) { unexpected_card_io(); }
card::Result count_card_files(std::string_view, std::size_t) { unexpected_card_io(); }
card::Status stat_card_file(std::string_view, card::Entry &) { unexpected_card_io(); }
card::Result read_card_data(std::string_view, std::size_t, std::span<std::uint8_t>) { unexpected_card_io(); }
card::Result write_card_data(std::string_view, std::size_t, std::span<const std::uint8_t>) { unexpected_card_io(); }
card::Status create_card_file(std::string_view) { unexpected_card_io(); }
card::Status create_card_directory(std::string_view) { unexpected_card_io(); }
card::Status set_card_directory_mode(std::string_view, std::uint16_t) { unexpected_card_io(); }
card::Status delete_card_entry(std::string_view) { unexpected_card_io(); }
card::Status format_card(bool) { unexpected_card_io(); }
}
namespace at1_scene_lists::stage_environment {
void reset_source() {}
void source_state(ps2::state::Stream &s) { s.tag("stageenv"); s.count(0); }
}
unsigned window_invalidations = 0;
void invalidate_window_instances() { ++window_invalidations; }
// Controlled dependencies of the verbatim native_labels_cold_boot helper.
// Exercise both an already active catalog and an environment-selected catalog
// that has not yet loaded, rather than stubbing out the production guard.
namespace at1_texture_labels {
bool cold_boot_required = false;
bool state_requires_cold_boot() { return cold_boot_required; }
}
namespace os {
std::string labels_environment;
std::string env(const char *name) {
    check(std::string_view(name) == "PS2_AT1_NATIVE_LABELS", "unexpected environment query");
    return labels_environment;
}
}
namespace renderer {
std::uint32_t timeline{};
std::uint32_t reset_source_timeline(std::uint64_t) { return ++timeline; }
std::uint32_t palette{};
std::uint64_t image{};
void state(state::Stream &s) {
    if (s.loading() && at1_display_source::owner.current())
        check(at1_display_source::owner.current()->epoch==scene_source::world_epoch.load(),
              "display source must restore before graphics state");
    s.pod(palette);s.pod(image);
}
}
#define BOUNDARY(N) namespace N { void state(state::Stream &) {} }
BOUNDARY(kernel) BOUNDARY(hw) BOUNDARY(dmac) BOUNDARY(vu)
BOUNDARY(vif)
namespace hip_scene { void source_state(state::Stream &) {} }
BOUNDARY(ipu) BOUNDARY(graphics_sync) BOUNDARY(iop) BOUNDARY(sif)
void publish_render_work() {}
struct Event { int id; std::uint64_t at; std::function<void()> action; };
std::vector<Event> g_events;
Event *g_next_event{};
std::function<void()> event_action(int,std::uint64_t) { throw std::runtime_error("unexpected event"); }
Options g_options;
std::uint64_t g_base=0x1122334455667788ull, g_frames=0x100000002ull, g_iop_synced=0xabcdef01;
std::int64_t g_given=-12345;
bool g_resumed{};
bool boot_started{};
unsigned restore_invalidations{};
namespace at1_effect_graph_cut {
struct Snapshot {
    bool active{};std::uint32_t root_sp{},owner{};std::uint64_t caller{};std::int32_t guest{-1};
    std::uint32_t next_pc{},next_sp{};std::uint64_t next_ra{};std::uint32_t route{},return_pc{};
};
void cancel() {++restore_invalidations;}
Snapshot snapshot(const Cpu&) {return {};}
void restore(const Snapshot &value,Cpu&) {check(!value.active,"unexpected effect in layout fixture");}
}
namespace hip_scene { void reset_source(bool) { ++restore_invalidations; } }
namespace at1_native_effect_assets { auto &session() { static struct Owner { void reset() { ++restore_invalidations; } } owner; return owner; } }
namespace iop::spu2 { void output_discontinuity() { ++restore_invalidations; } }
// Generated verbatim from actual runtime source, constants included.
#include "production_machine_state.inc"

struct Capture : state::Writer {
    std::size_t cpu{}, ram{}, frame{};
    void bytes(void *data, std::size_t size) override {
        if (data == &g_cpu) cpu=out.size();
        if (data == g_ram) ram=out.size();
        if (data == &g_frames) frame=out.size();
        state::Writer::bytes(data,size);
    }
};
}
using namespace ps2;
static void write(const std::filesystem::path &p, const std::vector<std::uint8_t> &b) {
    std::ofstream f(p,std::ios::binary); f.write(reinterpret_cast<const char*>(b.data()),b.size()); check(bool(f),"write fixture");
}
int main(int argc,char **argv) { try {
    check(argc==4,"MODE BLOB OUT_OR_STATE");
    const std::string mode=argv[1]; const auto blob=std::filesystem::path(argv[2]);
    std::string why;
    if (mode!="prefix-missing" && mode!="timeline") check(at1_native_resources::session().configure(blob,at1_native_resources::kElfSha256,why),why.c_str());
    if (mode=="prefix" || mode=="prefix-missing") {
        std::ifstream f(argv[3],std::ios::binary);
        std::vector<std::uint8_t> b(12+8+4+64+64*24); f.read(reinterpret_cast<char*>(b.data()),b.size()); b.resize(f.gcount());
        try {
            state::Reader r(b.data(),b.size()); char magic[8]; r.bytes(magic,8); std::uint32_t v{}; r.pod(v);
            if (const auto *error = state_header_error(magic, v)) throw std::runtime_error(error);
            at1_native_resources::session().state(r); std::cout<<"accepted\n";
        } catch(const std::exception &) { std::cout<<"refused\n"; }
        return 0;
    }
    if (mode=="timeline") {
        namespace display=::at1::display_resources;
        namespace field=::at1::field_grid;
        auto &display_owner=at1_display_source::owner;
        auto &collision=field::collision_owner();
        const display::SurfaceSpec display_spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
        const display::Scanout scanout{640,448,true,false};
        constexpr unsigned geometry_source=0xa00000;
        constexpr unsigned collision_map=0xa10000, collision_cells=collision_map+32;
        constexpr unsigned collision_surface=collision_cells+8;
        struct FixtureGeometry {};
        at1_geometry::world_retire.store(+[](std::uint32_t address,unsigned bytes) {
            check(address==0 && bytes==UINT32_MAX,"world retirement did not invalidate the timeline");
            ++restore_invalidations;
        });
        auto select = [](std::uint64_t image,std::uint32_t palette) {
            renderer::image=image;renderer::palette=palette;
        };
        const auto terrain_height=[&] {
            const auto *terrain=collision.field(g_ram,collision_map);
            check(terrain && terrain->cell(0,0),"checkpoint terrain unavailable");
            const auto &cell=*terrain->cell(0,0);
            return terrain->sample_height(cell,cell.origin,-1000.f,false);
        };
        const auto select_terrain=[&](std::uint8_t height) {
            collision.reset();
            st32(collision_map,0x01010000);
            st32(collision_map+12,collision_cells);
            st8(collision_cells,1);
            st32(collision_cells+4,collision_surface);
            st8(collision_surface,0);
            st8(collision_surface+1,height);
            st8(collision_surface+2,height);
            const auto *terrain=collision.field(g_ram,collision_map);
            check(terrain && terrain_height()==field::source_height_step(height),"test terrain did not load");
        };
        const auto project_actor=[](float x) {
            constexpr unsigned stack=0x1e00000;
            set32(g_cpu.r[29],stack);
            set32(g_cpu.r[31],0x127e40);
            set32(g_cpu.r[5],stack+64);
            set32(g_cpu.r[6],2);
            set32(g_cpu.r[19],0x1900000);
            set32(g_cpu.r[20],0x1900040);
            set32(g_cpu.r[30],0xd01850);
            at1_actor_projection::start(g_cpu,at1_model_transform::identity,true);
            const std::array<float,8> positions{x,1900.f,32.f,1.f,x+16.f,1916.f,32.f,1.f};
            at1_actor_projection::LocalPart local;
            local.count=2;
            std::memcpy(local.corners.data(),positions.data(),sizeof positions);
            auto *invocation=at1_actor_projection::active(g_cpu);
            auto group=std::make_shared<at1_hse_timeline::Group>(1);
            group->front().offset=g_cpu.r[19].w[0];group->front().width=16;
            invocation->pose={group,3,7,0};
            at1_actor_projection::observe_projection(g_cpu,*invocation,g_cpu.r[19].w[0],local);
            check(g_cpu.r[2].w[0]==0 && at1_actor_projection::current(g_cpu),"test actor was not admitted");
        };
        const auto check_projection=[](unsigned first_x) {
            const auto *part=at1_actor_projection::current(g_cpu);
            check(part && part->count==2 && part->corners.front().x16==first_x*16,
                  "checkpoint restored a different projected actor part");
            check(at1_actor_projection::active(g_cpu)->clip==at1_model_transform::identity,
                  "checkpoint restored a different actor transform");
            const auto *pose=at1_actor_projection::current_pose(g_cpu);
            const auto *source=at1_actor_projection::current_source(g_cpu);
            check(pose && pose->x==3 && pose->y==7 && source && source->width==16,
                  "checkpoint restored a different HSE cel");
        };
        auto load = [&](const auto &bytes) {
            bool started = false;
            const auto invalidations=restore_invalidations;
            const auto audio_resets=archive_audio_resets;
            const auto epoch=scene_source::world_epoch.load();
            Event old_event{};
            g_next_event=&old_event;
            const auto fixture=at1_geometry::world_resources.watch_input<FixtureGeometry>(geometry_source,16);
            check(fixture && at1_geometry::world_resources.lifetime(geometry_source)!=0,
                  "test world resource was not installed");
            check(load_state_data(bytes.data(), bytes.size(), started), "current checkpoint refused");
            check(started, "restore must invalidate the old owners");
            check(restore_invalidations==invalidations+5 && scene_source::world_epoch==epoch+1,
                  "admitted restore must retire each owner once");
            check(archive_audio_resets==audio_resets+1,"admitted restore must retire archive audio sources");
            check(g_next_event==nullptr,"restore retained the previous event cache");
            check(at1_geometry::world_resources.lifetime(geometry_source)==0,"restore retained a stale world resource");
        };
        g_frames=10;select(11,0x2211);
        const auto past_display=display_owner.initialize(0xade9c0,scene_source::world_epoch.load(),display_spec,scanout);
        display_owner.turn(0,{true,0x80332211,0});
        select_terrain(7);
        project_actor(1900.f);
        Capture past;machine_state(past);
        g_frames=99;select(22,0x2222);
        const auto future_display=display_owner.initialize(0xade9c0,scene_source::world_epoch.load(),display_spec,scanout);
        display_owner.turn(99,{true,0x80665544,0});
        select_terrain(12);
        project_actor(2000.f);
        Capture future;machine_state(future);
        const auto check_display=[&](const display::Lease &expected,std::uint32_t color) {
            const auto &actual=display_owner.current();
            check(actual && actual->colors==expected->colors && actual->depth==expected->depth &&
                  actual->lifetime==expected->lifetime && actual->epoch==scene_source::world_epoch.load() &&
                  at1_display_source::snapshot().last_clear.rgba==color,
                  "display resources or persistent clear changed on timeline restore");
        };
        // The first restore reuses old guest time but does not serialize host generation.
        auto &pointer=at1_desktop_pointer::session();
        load(past.out);
        check(g_frames==10 && renderer::palette==0x2211 && pointer.timeline==1,"rewind");
        check_display(past_display,0x80332211);
        check_projection(1900);
        check(terrain_height()==field::source_height_step(7),"rewind retained future collision");
        check(renderer::image==11,"restored source image ownership");
        select(33,0x3333);check(renderer::image==33 && renderer::palette==0x3333,"new explicit source selection");
        // Same sequencing as quick F8: a tail short read mutates source state, then
        // backup import must create a second timeline and restore both banks.
        load(future.out);
        check_display(future_display,0x80665544);
        check_projection(2000);
        check(terrain_height()==field::source_height_step(12),"restore retained past collision");
        auto partial=past.out;
        partial.erase(partial.end()-10, partial.end()-8); // preserve the valid envelope
        bool started = false;
        check(!load_state_data(partial.data(), partial.size(), started) && started &&
              g_frames==10 && pointer.timeline==3,"partial restore did not retire pointer epoch");
        check_display(past_display,0x80332211);
        check_projection(1900);
        check(terrain_height()==field::source_height_step(7),"partial restore retained future collision");
        load(future.out);
        check(g_frames==99 && pointer.timeline==4 && renderer::palette==0x2222,"rollback");
        check_display(future_display,0x80665544);
        check_projection(2000);
        check(terrain_height()==field::source_height_step(12),"rollback retained past collision");
        check(renderer::image==22 && renderer::palette==0x2222,"rollback did not restore source ownership");
        load(future.out);
        check(pointer.timeline==5 && input_resets==5,"repeated load must not reuse host generation");
        const auto invalidations = restore_invalidations;
        const auto windows = window_invalidations;
        const auto epoch = scene_source::world_epoch.load();
        const auto refuse = [&](const auto &bytes) {
            started = false;
            const auto resumed=g_resumed;
            const auto active=at1_fastboot::session().active;
            check(!load_state_data(bytes.data(), bytes.size(), started) && !started, "refused checkpoint began restore");
            check(restore_invalidations==invalidations && window_invalidations==windows &&
                  scene_source::world_epoch==epoch && pointer.timeline==5 && input_resets==5 &&
                  g_frames==99 && renderer::palette==0x2222 && g_resumed==resumed &&
                  at1_fastboot::session().active==active,"refused checkpoint touched live owners");
        };
        // Every cold-boot guard must reject before timeline retirement, even
        // when the incoming bytes form an otherwise valid current checkpoint.
        at1_widescreen::session().active=true;
        refuse(past.out);
        at1_widescreen::session().active=false;
        at1_text::cold_boot_required=true;
        refuse(past.out);
        at1_text::cold_boot_required=false;
        at1_texture_labels::cold_boot_required=true;
        refuse(past.out);
        at1_texture_labels::cold_boot_required=false;
        os::labels_environment="fixture.at1labels";
        refuse(past.out);
        os::labels_environment.clear();
        at1_fastboot::session().active=true;
        refuse(past.out);
        at1_fastboot::session().active=false;
        // Package identity, pending-continuation layout and the EE tag are
        // authenticated before any live owner is released, too.
        for (const auto at : {std::size_t(20), std::size_t(24), std::size_t(92), past.cpu-8}) {
            auto broken=past.out;
            broken[at]^=1;
            refuse(broken);
        }
        auto invalid=past.out;
        at1_fastboot::session().active=true;
        for (std::uint32_t version : {4u, 10u, 12u, 14u, 15u, kStateVersion-1, kStateVersion+1}) {
            std::memcpy(invalid.data()+8, &version, sizeof version);
            refuse(invalid);
        }
        check(at1_fastboot::session().active, "stale checkpoint canceled fastboot");
        const std::uint32_t current=kStateVersion;
        std::memcpy(invalid.data()+8, &current, sizeof current);
        invalid.back()=1;
        refuse(invalid);
        invalid.resize(12);
        refuse(invalid);
        check_display(future_display,0x80665544);
        const auto held_display=display_owner.current();
        retire_native_timeline(true);
        check(!display_owner.current() && held_display->colors==future_display->colors &&
              past_display->colors!=future_display->colors,
              "ELF retirement changed a retained display or kept its active owner");
        std::cout<<"native resource timeline and recovery PASS\n";
        return 0;
    }
    if (mode=="cold-boot-policy") {
        unsigned refused = 0;
        for (unsigned selection : {1u, 2u, 3u}) {
            at1_texture_labels::cold_boot_required = (selection & 1u) != 0;
            os::labels_environment = (selection & 2u) ? "fixture.at1labels" : "";
            auto expect_refusal = [&](state::Stream &stream) {
                try { machine_state(stream); }
                catch (const std::runtime_error &error) {
                    check(std::string_view(error.what()) ==
                        "native labels require process cold boot; memory cards unchanged",
                        "caption policy must refuse before any state reads");
                    ++refused;
                    return;
                }
                throw std::runtime_error("active caption policy accepted state IO");
            };
            Capture writer;
            expect_refusal(writer);
            check(writer.out.empty(), "caption refusal wrote a state prefix");
            // Any attempted read would throw the Stream truncation error instead.
            state::Reader reader(nullptr, 0);
            expect_refusal(reader);
        }
        at1_texture_labels::cold_boot_required = false;
        os::labels_environment.clear();
        Capture inactive;
        machine_state(inactive);
        check(!inactive.out.empty(), "inactive caption writer failed");
        std::cout << "{\"refused_before_io\":" << refused
                  << ",\"inactive_writer_accepted\":true}\n";
        return 0;
    }
    check(mode=="write","mode");
    const auto out=std::filesystem::path(argv[3]);
    at1_native_resources::Package package;
    std::ifstream bf(blob,std::ios::binary); std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(bf),{}};
    check(package.load(bytes,why),why.c_str());
    std::cout<<"{\"cpu_size\":"<<sizeof(Cpu)<<",\"pc_offset\":"<<offsetof(Cpu,pc)<<",\"name_sizes\":[";
    for(unsigned i=0;i<9;++i) std::cout<<(i?",":"")<<package.assets()[i].logical_name.size()+1;
    std::cout<<"],\"states\":[";
    for(unsigned count: {0u,2u,64u,65u}) {
        at1_native_resources::session().reset();
        if(count==65) {
            at1_native_resources::Session inactive;
            state::Writer w; inactive.state(w);
            state::Reader r(w.out.data(), w.out.size()); at1_native_resources::session().state(r);
        }
        g_cpu.pc=0x10243c;
        for(auto [p,v]: {std::pair{0x102298u,0x27bdfed0u},{0x100388u,0x27bdfff0u},{0x10243cu,0x0040882du},{0x1024d8u,0xdfb00110u}}) st32(p,v);
        for(unsigned i=0;i<count && count!=65;++i) {
            const auto &name=package.assets()[i%9].logical_name;
            const auto n=0x180000+i*128;
            std::memcpy(g_ram+n,name.c_str(),name.size()+1);
            g_cpu.r[4].w[0]=n; g_cpu.r[5].w[0]=0x190000+i*4;
            g_cpu.r[29].w[0]=0x1800000-i*0x10000; g_cpu.r[31].w[0]=0xface000;
            check(at1_native_resources::session().prepare(g_cpu)>0,"prepare pending");
        }
        st32(0x863dd0,0x900000);
        at1_battle_initiative::encounter.clear();
        at1_battle_initiative::encounter.begin(0x900000);
        auto &initiative = at1_battle_initiative::encounter.require(0x900000+at1_battle_initiative::queue_offset);
        initiative.insert(17, 0, 15);
        initiative.force(17);
        const auto actor=0x900000+0xdfee0;
        g_ram[actor+35817]=1; st32(actor+36,77); st32(actor+44,1234);
        const std::uint64_t decoy=7; std::memcpy(g_spr+kScratchpadSize-1596,&decoy,8);
        Capture w;
        const auto invalidations = window_invalidations;
        machine_state(w);
        check(window_invalidations == invalidations, "writer invalidated compiled window matches");
        const auto name="v"+std::to_string(kStateVersion)+"-"+std::to_string(count==65?0:count)+(count==65?"-inactive":"")+".state";
        write(out/name,w.out);
        std::cout<<(count?",":"")<<"{\"file\":\""<<name<<"\",\"cpu_offset\":"<<w.cpu<<",\"ram_offset\":"<<w.ram<<",\"frame_offset\":"<<w.frame<<",\"frame\":"<<g_frames<<",\"pc\":"<<g_cpu.pc<<",\"pending\":"<<(count==65?0:count)<<",\"active\":"<<(count!=65)<<"}";
    }
    std::cout<<"]}\n"; return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n"; return 1; } }
