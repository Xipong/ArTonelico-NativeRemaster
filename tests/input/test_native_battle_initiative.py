"""Exercise the retail battle initiative clock and UI lane against its AOT."""

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest

from test_native_battle_targets import ELF, GEN, ROOT, RUNTIME, extract
from aot_slices import block
from native_compilation_fixture import compilation


def script_writers(source):
    bodies = ''.join(block(source, lo, hi)
                     for lo, hi in ((0x190560, 0x190598), (0x190c30, 0x190c70)))
    return ('void script_writer(Cpu &c, unsigned command, unsigned) {\n'
            '  if (command) goto L_00190C30;\n'
            '  goto L_00190560;\n'
            + bodies + 'L_00191360:\n    finish(c);\n}\n')


def frame_observer(source):
    body = block(source, 0x1cf8b4, 0x1cf918)
    body = body.replace('unit_0039(c, 430u, depth + 1u)', 'running_battle(c, entry_1e7a84, depth + 1u)')
    body = body.replace('unit_0033(c, 317u, depth + 1u)', 'publish_battle_frame(c)')
    return 'void observe_during_battle_frame(Cpu &c, unsigned depth) {\n' + body + '}\n'


def test_retail_battle_initiative(tmp_path):
    if not GEN or not ELF or not GEN.is_dir() or not ELF.is_file():
        pytest.skip('installed retail ELF and generated AOT required')
    product = compilation('resource', raw=GEN, elf=ELF)
    files = product.original
    original = files['unit_0039.cpp'].decode()
    replacement = product.files['unit_0039.cpp'].decode()
    original = original.replace('unit_0034(c, 19u, depth + 1u)', 'battle_update(c)')
    replacement = replacement.replace('unit_0034(c, 19u, depth + 1u)', 'battle_update(c)')
    span = ((0x1e69ec, 0x1e7ddc),)
    scripts = files['unit_0024.cpp'].decode()
    declarations = []
    for pc in (0x1e69ec, 0x1e6b34, 0x1e6cd8, 0x1e6f20, 0x1e7050, 0x1e70f4, 0x1e720c, 0x1e7a84,
               0x1e74e0, 0x1e74f8, 0x1e7588, 0x1e7590, 0x1e7598, 0x1e766c, 0x1e7710, 0x1e7934,
               0x1e799c, 0x1e7a0c, 0x1e7b18, 0x1e7b58, 0x1e7b98, 0x1e7bf4, 0x1e7c4c,
               0x1e7c6c, 0x1e7d68, 0x1e7da4):
        entry = re.search(rf'^    case (\d+u): goto L_{pc:08X};', original, re.M)[1]
        declarations.append(f'constexpr unsigned entry_{pc:x} = {entry};\n')
    (tmp_path / 'sources.hpp').write_text(
        ''.join(declarations)
        + extract('0021', files['unit_0021.cpp'].decode(), ((0x1848cc, 0x18496c),))
        + extract('0034', files['unit_0034.cpp'].decode(), ((0x1d354c, 0x1d35dc), (0x1d3710, 0x1d3778),
                                                         (0x1d385c, 0x1d38b0)))
        + extract('0035', files['unit_0035.cpp'].decode(), ((0x1d73e4, 0x1d759c),))
        + extract('0044', files['unit_0044.cpp'].decode(), ((0x213560, 0x213570),))
        + extract('00B4', files['unit_00B4.cpp'].decode(), ((0x3d0538, 0x3d0588),))
        + extract('00B5', files['unit_00B5.cpp'].decode(), ((0x3d5f00, 0x3d5f58),))
        + 'namespace retail {\n' + extract('0039', original, span) + script_writers(scripts) + '}\n'
        + 'namespace native {\n' + extract('0039', replacement, span)
        + script_writers(product.files['unit_0024.cpp'].decode()) + '}\n'
        + frame_observer(files['unit_0033.cpp'].decode())
    )
    binary = tmp_path / 'battle-initiative'
    cmd = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or 'clang++')
    cmd += ['-std=c++20', '-O1', '-Wno-attributes', '-I'+str(ROOT/'native'), '-I'+str(RUNTIME/'include'), '-I'+str(RUNTIME.parent / 'core/runtime/include'),
            '-I'+str(tmp_path), str(Path(__file__).with_name('native_battle_initiative_cpu.cpp')), '-o', str(binary)]
    for args in (cmd, [str(binary), str(ELF)]):
        run = subprocess.run(args, text=True, capture_output=True, timeout=120)
        assert run.returncode == 0, run.stdout + run.stderr


def test_skill_and_turn_lifecycle_without_retail(tmp_path):
    """Native owner regressions: no private ELF, AOT or renderer required."""
    source = tmp_path / 'battle-lifecycle.cpp'
    source.write_text(r'''
#include "at1_battle_admission_source.hpp"
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N, T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8, std::uint8_t) LOAD(16, std::uint16_t) LOAD(32, std::uint32_t) LOAD(64, std::uint64_t)
#define STORE(N, T) void slow_st##N(std::uint32_t, T) { throw std::runtime_error("unexpected IO store"); }
STORE(8, std::uint8_t) STORE(16, std::uint16_t) STORE(32, std::uint32_t) STORE(64, std::uint64_t)
}

using namespace ps2;
namespace initiative = ps2::at1_battle_initiative;
namespace targets = ps2::at1_battle_targets;
constexpr auto B = 0x1000000u, Q = B + initiative::queue_offset;
constexpr auto T = B + targets::guest_plan_offset;
constexpr auto C = 0x900000u;

void check(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}

int main() {
    try {
        initiative::Timeline empty;
        empty.insert(7, 0, 0);
        empty.choose_ready();
        check(empty.acting() == 7, "live turn was not selected");
        empty.remove(7);
        empty.choose_ready();
        check(empty.acting() == -1, "empty queue selected its retired last turn");

        targets::begin(B);
        initiative::encounter.begin(B);
        st32(targets::battle_pointer, B);
        const auto author = targets::combatant_address(B, 0);
        const auto opponent = targets::combatant_address(B, 1);
        const auto singer = targets::combatant_address(B, 22);
        st16(B + targets::combatant_count, 2);
        for (auto address : {author, opponent}) {
            st8(address + 35817, 1);
            st8(address + 35792, 1);
            st8(address + 35793, 1);
        }
        st32(author + 36, 7);
        st32(opponent + 36, 8);
        st32(opponent + 32, 1);

        auto& order = initiative::timeline(Q);
        order.insert(7, 1, 0);
        order.insert(8, 2, 0);
        st8(opponent + 35817, 0);
        initiative::choose_ready(Q);
        check(order.size() == 1 && order.acting() == 7, "retired ready turn blocked a live actor");
        order.remove(7);
        initiative::choose_ready(Q);
        check(order.acting() == -1, "admission selected an empty roster");

        // A missing actor must not borrow a status or priority from RAM zero.
        st16(642, 1);
        st32(72, 0x7fffffffu);
        order.insert(8, 2, 1);
        initiative::tick(Q);
        check(order.time(8) == 0, "missing actor borrowed a stop flag");
        check(initiative::initial_priority(0) == 0, "missing actor borrowed a priority");
        initiative::choose_ready(Q);
        check(order.size() == 0 && order.acting() == -1, "expired actor remained ready");

        st8(opponent + 35817, 1);
        check(targets::build(T, 0, author) == 1, "valid skill target lost");
        check(targets::build(T, 0, author + 1) == 0, "misaligned skill author was accepted");
        auto& plan = targets::encounter.require(T);
        check(plan.ordered(targets::Order::ascending_x).empty() && plan.committed().empty(),
              "invalid skill author retained a previous target");
        check(targets::build(T, 0, author) == 1, "valid author failed after rejection");
        st32(author + 36, 0xffffffffu);
        check(targets::build(T, 0, author) == 0, "retired skill author was accepted");
        st32(author + 36, 7);
        check(targets::automatic_team_mask(0, 0) == 0, "missing author borrowed side");

        // Preserve the retail cursor contract, including holes after KO.
        plan.append(8);
        plan.append(7);
        st8(opponent + 35817, 0);
        st32(C, 0);
        check(targets::next(T, C) == 0 && ld32(C) == 1, "removed target changed cursor semantics");
        check(targets::next(T, C) == author && ld32(C) == 2, "next live target was lost");

        st16(B + targets::combatant_count, 32767);
        st8(singer + 35815, 1);
        st8(singer + 35817, 1);
        st32(singer + 36, 9);
        check(initiative::interrupt_actor(B) == singer, "bounded roster lost its last live singer");
        order.force(8);
        st8(0x8000 + 3047, 1);
        check(initiative::eligible_interrupt_actor(B) == singer, "removed acting ID borrowed a song flag");
        const auto selected = initiative::interrupt_identity(Q, singer);
        for (unsigned i = 0; i < initiative::capacity; ++i)
            order.insert(1000 + i, 0, 1);
        initiative::admission(B).start(true);
        check(!initiative::admit_interrupt(Q), "full timeline admitted another interrupt");
        initiative::schedule_interrupt(Q, selected, 1);
        check(order.size() == initiative::capacity, "full timeline was mutated by interrupt");
        order.remove(1000);
        st8(singer + 35817, 0);
        check(initiative::interrupt_actor(B) == 0, "retired singer or out-of-range slot selected");
        initiative::schedule_interrupt(Q, selected, 1);
        check(order.size() == initiative::capacity - 1, "retired singer was scheduled");

        // The portrait call splits singer selection from insertion. A live
        // slot alone is not proof that the original request is still valid.
        st16(B + targets::combatant_count, 23);
        st8(singer + 35817, 1);
        check(initiative::admit_interrupt(Q) == singer, "valid interrupt was not admitted");
        initiative::schedule_interrupt(Q, singer, 79);
        check(order.size() == initiative::capacity - 1, "legacy pointer was treated as a live identity");
        st32(singer + 32, 1);
        st32(singer + 36, 10);
        initiative::schedule_interrupt(Q, selected, 79);
        check(order.size() == initiative::capacity - 1, "opponent inherited the singer's turn");
        st32(singer + 32, 0);
        initiative::schedule_interrupt(Q, selected, 79);
        check(order.size() == initiative::capacity - 1, "replacement singer inherited a turn");
        targets::assign_combatant_id(singer, 9);
        initiative::schedule_interrupt(Q, selected, 79);
        check(order.size() == initiative::capacity - 1, "reused actor ID inherited a turn");
        const auto reselected = initiative::interrupt_identity(Q, singer);
        st16(B + targets::combatant_count, 22);
        initiative::schedule_interrupt(Q, reselected, 79);
        check(order.size() == initiative::capacity - 1, "slot outside the roster received a turn");
        // Roster compaction moves the actor, not the ID's lifetime.
        st8(singer + 35817, 0);
        st8(author + 35815, 1);
        st32(author + 36, 9);
        initiative::schedule_interrupt(Q, reselected, 79);
        check(order.size() == initiative::capacity && order.row(0).actor == 9 &&
              order.row(0).portrait == 79 && order.row(0).remaining == 0,
              "live singer lost the immediate turn or portrait");

        targets::encounter.end(B);
        initiative::encounter.end(B);
        constexpr auto New = B + 0x200000u, NT = New + targets::guest_plan_offset;
        targets::begin(New);
        auto& new_plan = targets::encounter.require(NT);
        new_plan.append(42);
        st32(C, 17);
        check(targets::build(T, 0, author) == 0, "retired encounter accepted a skill");
        check(targets::next(T, C) == 0 && ld32(C) == 17, "retired encounter advanced effect cursor");
        check(new_plan.committed().size() == 1 && new_plan.committed_at(0) == 42,
              "retired effect mutated the replacement encounter");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
''', encoding='utf-8')
    binary = tmp_path / 'battle-lifecycle'
    cmd = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or 'clang++')
    cmd += ['-std=c++20', '-O1', '-Wno-attributes', '-I'+str(ROOT/'native'),
            '-I'+str(RUNTIME/'include'), '-I'+str(RUNTIME.parent / 'core/runtime/include'), str(source), '-o', str(binary)]
    for args in (cmd, [str(binary)]):
        run = subprocess.run(args, text=True, capture_output=True, timeout=120)
        assert run.returncode == 0, run.stdout + run.stderr
