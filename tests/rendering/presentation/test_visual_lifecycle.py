"""Simulation membership stamps visual births and retirements before drawing."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_source_membership_is_independent_of_draw_visibility(tmp_path):
    unit = tmp_path / 'visual-lifecycle.cpp'
    unit.write_text(r'''
#include "at1_scene_capture.hpp"
#include <cassert>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint64_t cycles{};
std::uint64_t now() {return cycles;}
}
using namespace ps2;
struct Death {unsigned address,bytes;std::uint64_t cycles;};
std::vector<Death> deaths;
std::uint64_t source_frame() {return 1;}
void retire(unsigned address,unsigned bytes) {deaths.push_back({address,bytes,ps2::now()});}
int main() {
    namespace registry=at1_scene_registry;
    namespace capture=at1_scene_capture;
    capture::configure(false,source_frame);
    at1_geometry::world_retire.store(retire);
    constexpr unsigned slot=3,address=0x1000000;
    cycles=kEeClock/60;
    registry::source_register(registry::original_base+slot*4,address);
    const auto first=registry::actors.registration(slot);
    const auto &owner=capture::actor_scene::actors[slot];
    assert(owner.address==address && owner.registration==first.generation);
    assert(owner.birth_time.epoch==scene_source::visual_epoch && owner.birth_time.time_ns==16'666'666);
    assert(deaths.empty());
    // No draw/resolve of this actor occurs before storage is reused.
    cycles=2*(kEeClock/60);
    registry::source_register(registry::original_base+slot*4,address);
    assert(deaths.size()==1 && deaths.back().address==address && deaths.back().bytes==registry::actor_bytes);
    assert(deaths.back().cycles==cycles && owner.birth_time.time_ns==33'333'333);
    assert(owner.registration>first.generation);
    cycles=3*(kEeClock/60);
    registry::source_register(registry::original_base+slot*4,0);
    assert(deaths.size()==2 && deaths.back().cycles==cycles && !owner.address && !owner.birth_time.epoch);
    // The transform changes after a long rest. Every part starts moving
    // at the previous simulation observation, including the sparse ordinal.
    cycles=4*(kEeClock/60);
    registry::source_register(registry::original_base+slot*4,address);
    const auto put=[](unsigned a,float value){std::memcpy(g_ram+a,&value,sizeof(value));};
    put(address+64+140,1);put(address+64+144,1);
    Cpu cpu{};cpu.r[16].w[0]=address;
    auto &actor=capture::actor_scene::actors[slot];
    capture::actor_scene::Parameters local{};
    local.sprites=true;local.sx=local.sy=std::bit_cast<unsigned>(1.f);
    at1_actor_projection::SourcePart part{};part.width=8;part.height=12;part.x_scale=part.y_scale=4096;
    for(unsigned ordinal:{0u,9u})assert(capture::actor_scene::prepare_part(actor,ordinal,part,local,1));
    auto prior=actor.parts[9].draw;
    for(unsigned tick=5;tick<=20;++tick) {
        cycles=tick*(kEeClock/60);
        if(tick==20)put(address+64+140,3);
        capture::actor_scene::simulation_updated(cpu);
    }
    auto sampled=actor.parts[9].draw;
    const auto &state=sampled.visual;
    const auto begin=scene_source::source_time_ns(19*(kEeClock/60),kEeClock);
    const auto end=scene_source::source_time_ns(cycles,kEeClock);
    state->object->sample(sampled,begin);assert(sampled.model==prior.model);
    state->object->sample(sampled,end);assert(sampled.model==actor.parts[9].draw.model);
    assert(sampled.model!=prior.model);
    auto earlier=sampled;state->object->sample(earlier,begin+(end-begin)/2);
    assert(earlier.model!=prior.model && earlier.model!=sampled.model);
    capture::configure(false);
    at1_geometry::world_retire.store(nullptr);
}
''')
    binary = tmp_path / 'visual-lifecycle'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
                    '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-I', str(ROOT / 'native'), '-I', str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I', str(ROOT / 'upstream/runtime/engine/include'), str(unit), '-o', str(binary)],
                   check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=10)
