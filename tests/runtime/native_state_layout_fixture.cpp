// Exercise the linked runtime writer/loader using synthetic game state.
#include "at1_native_resources.hpp"
#include "at1_battle_targets_source.hpp"
#include "at1_field_collision.hpp"
#include "at1_display_source.hpp"
#include "at1_actor_projection.hpp"
#include "at1_hip_scene.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <tuple>

namespace fixture { extern bool labels_cold_boot; }
using namespace ps2;
static void check(bool ok, const std::string &why) { if (!ok) throw std::runtime_error(why); }
static auto read(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    check(bool(file), "cannot open checkpoint");
    std::vector<std::uint8_t> bytes(file.tellg());
    file.seekg(0);
    check(bool(file.read(reinterpret_cast<char *>(bytes.data()), bytes.size())), "cannot read checkpoint");
    return bytes;
}

int main(int argc, char **argv) { try {
    check(argc == 4, "MODE BLOB OUT_OR_STATE");
    const std::string mode = argv[1];
    const auto blob = std::filesystem::path(argv[2]);
    std::string why;
    hip_scene::reset_source(true);
    if (mode != "load-without-resources" && mode != "timeline" && mode != "write")
        check(at1_native_resources::session().configure(blob, at1_native_resources::kElfSha256, why), why);
    if (mode == "load" || mode == "load-without-resources" || mode == "read-frame") {
        const auto bytes = read(argv[3]);
        if (!load_state(bytes.data(), bytes.size())) std::cout << "refused\n";
        else if (mode == "read-frame") std::cout << frame_count() << '\n';
        else std::cout << "accepted\n";
        return 0;
    }
    if (mode == "timeline") {
        namespace display=::at1::display_resources;
        namespace field=::at1::field_grid;
        auto &display_owner=at1_display_source::owner;
        auto &collision=field::collision_owner();
        const display::SurfaceSpec display_spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
        const display::Scanout scanout{640,448,true,false};
        constexpr unsigned collision_map=0xa10000, collision_cells=collision_map+32;
        constexpr unsigned collision_surface=collision_cells+8;
        const auto terrain_height=[&] {
            const auto *terrain=collision.field({g_ram,kRamSize},collision_map);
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
            const auto *terrain=collision.field({g_ram,kRamSize},collision_map);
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
        const auto check_display=[&](const display::Lease &expected,std::uint32_t color) {
            const auto &actual=display_owner.current();
            check(actual && actual->colors==expected->colors && actual->depth==expected->depth &&
                  actual->lifetime==expected->lifetime && actual->epoch==scene_source::world_epoch.load() &&
                  at1_display_source::snapshot().last_clear.rgba==color,
                  "display resources or persistent clear changed on timeline restore");
        };

        const auto folder = std::filesystem::path(argv[3]);
        auto save = [&](const char *name) {
            const auto path = folder / name;
            check(save_state(path.string()), "failed to save timeline");
            return read(path);
        };
        const auto history = display_owner.initialize(0xade9c0,scene_source::world_epoch.load(),display_spec,scanout);
        display_owner.turn(0,{true,0x80332211,0});
        select_terrain(7);
        project_actor(1900.f);
        const auto past = save("past.state");
        check(past.size() < kRamSize, "sparse fixture still contains a full EE dump");

        const auto current = display_owner.initialize(0xade9c0,scene_source::world_epoch.load(),display_spec,scanout);
        display_owner.turn(99,{true,0x80665544,0});
        select_terrain(12);
        project_actor(2000.f);
        const auto future = save("future.state");
        auto restore = [](const auto &bytes) { return load_state(bytes.data(),bytes.size()); };
        // A bad page map must fail preflight, before retiring any live owner.
        auto bad_directory = past;
        constexpr auto first_bit = 12 + (8 + 4 + 64 + 64 * 24) + 8 + sizeof(Cpu) + 16;
        bad_directory.at(first_bit) ^= 1;
        check(!restore(bad_directory), "bad EE page directory accepted");
        check_display(current,0x80665544);
        check_projection(2000);
        check(terrain_height()==field::source_height_step(12), "bad directory replaced live RAM");
        check(restore(past), "valid past checkpoint rejected");
        check_display(history,0x80332211);
        check_projection(1900);
        check(terrain_height()==field::source_height_step(7), "rewind retained future collision");
        check(restore(future), "valid future checkpoint rejected");
        auto partial = past;
        partial.erase(partial.end()-10, partial.end()-8);
        check(!restore(partial), "truncated checkpoint accepted");
        check(restore(future), "rollback rejected");
        check_display(current,0x80665544);
        check_projection(2000);
        check(terrain_height()==field::source_height_step(12), "rollback retained past collision");
        auto corrupt = past;
        corrupt.front() ^= 1;
        check(!restore(corrupt), "invalid header accepted");
        check_display(current,0x80665544);
        check_projection(2000);
        check(terrain_height()==field::source_height_step(12), "rejected checkpoint changed collision");
        std::cout << "native resource timeline and recovery PASS\n";
        return 0;
    }
    if (mode == "cold-boot-policy") {
        const auto dir = std::filesystem::path(argv[3]);
        const auto path = (dir / "captions.state").string();
        check(save_state(path), "inactive captions blocked save");
        const auto saved = read(path);
        const auto pc = g_cpu.pc;
        for (unsigned selection : {1u,2u,3u}) {
            fixture::labels_cold_boot = (selection & 1u) != 0;
            check(os::set_env("PS2_AT1_NATIVE_LABELS", (selection & 2u) ? "fixture.at1labels" : ""),
                  "failed to set label selection");
            g_cpu.pc = pc + selection;
            check(!save_state(path) && read(path)==saved, "refused save changed checkpoint");
            check(!load_state(saved.data(),saved.size()) && g_cpu.pc==pc+selection,
                  "refused load changed CPU state");
        }
        std::cout << "caption policy PASS\n";
        return 0;
    }
    check(mode=="write","mode");
    const auto out=std::filesystem::path(argv[3]);
    at1_native_resources::Package package;
    check(package.load(read(blob), why), why);
    std::cout << "[";

    st32(0x863dd0,0x900000);
    at1_battle_targets::begin(0x900000);
    at1_battle_initiative::encounter.begin(0x900000);
    auto &initiative = at1_battle_initiative::encounter.require(0x900000+at1_battle_initiative::queue_offset);
    initiative.insert(17, 0, 15);
    initiative.force(17);
    const auto actor=0x900000+0xdfee0;
    g_ram[actor+35817]=1; st32(actor+36,77); st32(actor+44,1234);
    const std::uint64_t decoy=7; std::memcpy(g_spr+kScratchpadSize-1596,&decoy,8);
    bool first = true;
    for (auto [name, count, active] : {
            std::tuple{"0-inactive.state", 0u, false}, {"0.state", 0u, true},
            {"2.state", 2u, true}, {"64.state", 64u, true}}) {
        auto &resources = at1_native_resources::session();
        resources.reset();
        if (active && !resources.ready())
            check(resources.configure(blob, at1_native_resources::kElfSha256, why), why);
        g_cpu.pc=0x10243c;
        for(auto [p,v]: {std::pair{0x102298u,0x27bdfed0u},{0x100388u,0x27bdfff0u},{0x10243cu,0x0040882du},{0x1024d8u,0xdfb00110u}}) st32(p,v);
        for(unsigned i=0;i<count;++i) {
            const auto name=package.assets()[i % package.assets().size()].logical_name();
            const auto n=0x180000+i*128;
            std::memcpy(g_ram+n,name.data(),name.size());g_ram[n+name.size()]=0;
            g_cpu.r[4].w[0]=n; g_cpu.r[5].w[0]=0x190000+i*4;
            g_cpu.r[29].w[0]=0x1800000-i*0x10000; g_cpu.r[31].w[0]=0xface000;
            check(at1_native_resources::session().prepare(g_cpu)>0,"prepare pending");
        }
        check(save_state((out/name).string()), "save public checkpoint");
        std::cout << (first ? "" : ",") << "{\"file\":\"" << name << "\",\"frame\":" << frame_count()
                  << ",\"pc\":" << g_cpu.pc << ",\"pending\":" << count
                  << ",\"active\":" << active << "}";
        first = false;
    }
    std::cout << "]\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n"; return 1; } }
