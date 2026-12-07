#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected source read"); }
}
namespace {
void check(bool value, const char *reason) { if (!value) throw std::runtime_error(reason); }
}
int main(int argc, char **argv) { try {
    using namespace ps2;
    using namespace ps2::at1_widescreen;
    check(argc==2, "ELF path required");
    std::ifstream file(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()==9974324, "unexpected ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    std::fill(std::begin(g_spr),std::end(g_spr),0x93);
    const auto ram=std::vector<std::uint8_t>(std::begin(g_ram),std::end(g_ram));
    const auto spr=std::vector<std::uint8_t>(std::begin(g_spr),std::end(g_spr));
    Cpu cpu{};
    auto *bytes=reinterpret_cast<std::uint8_t *>(&cpu);
    for(unsigned i=0;i<sizeof cpu;++i) bytes[i]=static_cast<std::uint8_t>(i*137u+91u);
    const auto original_cpu=cpu;
    Patch disabled;
    disabled.observe_projection_3d(cpu); disabled.observe_projection_2d(cpu);
    check(!disabled.observation_3d_hits()&&!disabled.observation_2d_hits(),"disabled observation");
    check(disabled.take_source_content().projected_scene,"classic 3D source owns motion");
    check(disabled.take_source_content().projected_scene,"repeated gameplay bank keeps ownership");
    disabled.observe_projection_2d(cpu);
    disabled.movie_packet();
    const auto mixed=disabled.take_source_content();
    check(mixed.movie_packet && !mixed.projected_scene,"movie strips override a projection");
    check(!disabled.take_source_content().projected_scene,"repeated film has no gameplay motion");
    disabled.observe_projection_3d(cpu);
    check(disabled.take_source_content().projected_scene,"gameplay resumes after film");
    disabled.reset_presentation_timeline();
    check(!disabled.take_source_content().projected_scene,"restored timeline discards earlier evidence");
    check(!disabled.begin_frame(1),"disabled frame");
    check(!disabled.finish_frame(1).frame_id,"disabled seal");

    std::string error;
    auto corrupted=elf;corrupted.back()^=1;
    check(!disabled.bind_cold_boot(corrupted,error)&&!error.empty(),"full source digest mismatch");
    check(std::memcmp(ram.data(),g_ram,kRamSize)==0,"rejected digest changed RAM");
    g_ram[0xa77b7c]^=1;
    const auto mismatched=std::vector<std::uint8_t>(std::begin(g_ram),std::end(g_ram));
    check(!disabled.bind_cold_boot(elf,error)&&!error.empty(),"source RAM mismatch");
    check(std::memcmp(mismatched.data(),g_ram,kRamSize)==0,"rejected source changed RAM");
    g_ram[0xa77b7c]^=1;
    constexpr auto actor_projector=0x128f2c;
    g_ram[actor_projector]^=1;
    check(!disabled.bind_cold_boot(elf,error)&&error=="actor projector source mismatch",
          "modified actor projector accepted");
    check(g_ram[actor_projector]==(ram[actor_projector]^1),"rejected actor source changed RAM");
    g_ram[actor_projector]^=1;

    Patch enabled;
    check(enabled.bind_cold_boot(elf,error),"successful binding");
    check(error.empty()&&enabled.enabled(),"bound state");
    check(std::memcmp(ram.data(),g_ram,kRamSize)==0,"successful binding changed RAM");
    check(ld32(0xa77b74)==0x44800000 && ld32(0xa77b7c)==0xc4800000,"source side planes changed");
    check(!enabled.bind_cold_boot(elf,error)&&enabled.enabled(),"repeat binding changed state");
    for(unsigned i=0;i<4096;++i) {
        cpu.f[0]=0x7f800001u+i;cpu.f[24]=~cpu.f[0];cpu.r[20].w[0]=0xfffffff0u+i;
        const auto before=cpu;
        enabled.observe_projection_3d(cpu); enabled.observe_projection_2d(cpu);
        check(std::memcmp(&before,&cpu,sizeof cpu)==0,"observation changed CPU/FPU state");
    }
    check(std::memcmp(ram.data(),g_ram,kRamSize)==0,"observation changed RAM");
    check(std::memcmp(spr.data(),g_spr,kScratchpadSize)==0,"observation changed scratchpad");
    check(enabled.observation_3d_hits()==4096&&enabled.observation_2d_hits()==4096,"observation diagnostics");
    check(enabled.begin_frame(10),"first source frame");
    check(enabled.finish_frame(10).scene_observations==0,"unowned observation leaked into frame");
    check(enabled.begin_frame(11),"next source frame");
    enabled.observe_projection_3d(cpu); enabled.observe_projection_2d(cpu);
    const auto scene=enabled.finish_frame(11);
    check(scene.frame_id==11&&scene.scene_observations==2&&!scene.movie_draws,"owned scene observations");
    check(!enabled.finish_frame(11).frame_id,"repeated frame seal");
    check(enabled.begin_frame(12),"movie frame");
    enabled.movie_packet();enabled.observe_projection_2d(cpu);
    const auto movie=enabled.finish_frame(12);
    check(movie.scene_observations==1&&movie.movie_draws==1&&movie.aspect==DisplayAspect::native_4_3,"movie precedence");
    check(enabled.begin_frame(13),"interrupted frame");
    enabled.observe_projection_3d(cpu);
    check(!enabled.begin_frame(12),"stale begin accepted");
    check(!enabled.finish_frame(13).frame_id,"stale begin retained previous ownership");
    check(enabled.begin_frame(14)&&!enabled.finish_frame(14).scene_observations,"stale observations retained");
    cpu=original_cpu;enabled.observe_projection_2d(cpu);
    check(std::memcmp(&cpu,&original_cpu,sizeof cpu)==0,"unowned source CPU changed");
    std::cout<<"PASS read-only binding, 4096 observer cases, CPU/RAM/scratch immutability, frame and movie lifetime\n";
    return 0;
} catch(const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; } }
