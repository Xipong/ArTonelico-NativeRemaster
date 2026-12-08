"""Drive the original Cosmosphere node offer through both one-ring routes."""
import os
import struct
from pathlib import Path

import pytest

from story_admission_source import run_fixture, source
from game_source_bindings import ElfImage
from artonelico_resources import parse_evd
from instrument_resource_units import block, instrument_shurelia_school


def test_chapel_failure_commands():
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    directory = Path(installed) / 'assets/rpk/Event' if installed else None
    if not directory:
        pytest.skip('requires retail EVD 823')
    event = parse_evd((directory / '823.evd').read_bytes())
    words = struct.unpack(f'<{len(event.command_blocks[0]) // 4}I', event.command_blocks[0])
    # Both one-ring endings promise another attempt, clear only 823, and then
    # leave the dive. The success branch has no such history write.
    exits = [i for i, word in enumerate(words) if word == 0x7ffff044]
    assert [words[i:i + 5] for i in exits] == [(0x7ffff044, 823, 0, 0x7ffff0f8, 1)] * 2
    for i, dialogue in zip(exits, (199, 203)):
        assert (0x7ffff05e, dialogue, dialogue + 3) in zip(words[i-20:i], words[i-19:i+1], words[i-18:i+2])


@pytest.mark.parametrize('fixed', [False, True], ids=['retail', 'remaster'])
def test_level_five_school_offer(raw_aot, tmp_path, fixed):
    elf = Path(os.environ['AT1_ELF'])
    event = (raw_aot / 'unit_0025.cpp').read_text()
    dive = (raw_aot / 'unit_007A.cpp').read_text()
    transform = instrument_shurelia_school(event, ElfImage(elf.read_bytes())) if fixed else None
    state = (raw_aot / 'unit_0022.cpp').read_text()
    next_event = (raw_aot / 'unit_0026.cpp').read_text()
    # The retail classifier crosses the unit boundary for its fifth alternative.
    classifier = event[:event.rindex('    [[clang::musttail]] return unit_0026(c, 1u, depth);')]
    classifier += next_event[next_event.index('L_00198000:\n'):]
    classifier = classifier.replace('[[clang::musttail]] return unit_0025(c, 534u, depth);', 'goto L_00197E8C;')
    classifier = classifier.replace('[[clang::musttail]] return unit_0026(c, 2u, depth);', 'goto L_00198008;')
    # Observe the ID passed into EVD loading; running dialogue needs the entire PLAYER.
    launch = ('L_00196030:\n    extern int launched; launched = c.r[4].sw[0];\n'
              '    c.pc = c.r[31].w[0];\nL_00196034:\n')
    card = (raw_aot / 'unit_000E.cpp').read_text()
    checksum = (raw_aot / 'unit_000F.cpp').read_text()
    memory = (raw_aot / 'unit_00B5.cpp').read_text()

    def host_return(pc, name, body):
        return (name, f'L_{pc:08X}:\n{body}\nc.pc = c.r[31].w[0];\nL_{pc+4:08X}:\n', pc + 4)

    cpp = source(raw_aot, transform, {
        0x13b494: ('write_save', card, 0x13b584),
        0x13b708: ('read_save', card, 0x13b85c),
        0x13b350: ('section_offset', card, 0x13b380),
        0x13c7b0: ('checksum', checksum, 0x13c804),
        0x3d5acc: ('copy_section', memory, 0x3d5b7c),
        0x100388: host_return(0x100388, 'allocate', 'c.r[2].w[0] = 0x1a00000;'),
        0x143538: host_return(0x143538, 'pre_load', ''),
        0x3d5b7c: host_return(0x3d5b7c, 'clear_buffer',
                              'std::memset(g_ram + c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]);'),
        0x196030: ('event_load', launch, 0x196034),
        0x1978c0: ('dive_entry_events', event, 0x1978ec),
        0x197a78: ('index_events', event, 0x197c3c),
        0x197c3c: ('trigger_type', event, 0x197d1c),
        0x197d1c: ('trigger_bucket', event, 0x197e0c),
        0x197e0c: ('classify_events', classifier, 0x198134),
        0x18b334: ('level_available', state, 0x18b388),
        0x18b388: ('talk_level', state, 0x18b3e0),
        0x18b3e0: ('talk_points', state, 0x18b44c),
        0x18b44c: ('level_requirement', state, 0x18b4ec),
        0x18b4ec: ('reset_event', state, 0x18b50c),
        0x1985a8: ('event_clock', next_event, 0x1985c8),
        0x197214: ('search_events', event, 0x19740c),
        0x1979c8: ('search_node', event, 0x1979f0),
        0x197a18: ('repeatable', event, 0x197a78),
        0x2ea394: ('offer_slot', dive, 0x2ea4b0),
        0x2ea4b0: ('free_offer', dive, 0x2ea5a4),
        0x2ea5a4: ('node_price', dive, 0x2ea6b4),
    })
    # Execute the stock record writer up to its notification and the stock
    # flag opcode up to its interpreter continuation.
    start = block(event, 0x19615c, 0x196184).split('    c.budget -= 3;')[0]
    start = start.replace('unit_0026(c, 28u, depth + 1u)', 'event_clock(c, depth + 1u)')
    finish = block((raw_aot / 'unit_0024.cpp').read_text(), 0x1923dc, 0x192404)
    finish = finish.replace('[[clang::musttail]] return unit_0025(c, 156u, depth);', 'return;')
    cpp += f'void record_start(Cpu& c, unsigned depth) {{\n{start}}}\n'
    cpp += f'void flag_command(Cpu& c) {{\n{finish}}}\n'
    cpp += f'constexpr bool fixed = {str(fixed).lower()};\n'
    cpp += r"""
int launched;
namespace ps2 {
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("save read outside guest RAM"); }
void slow_st128(unsigned, const Reg128&) { throw std::runtime_error("save write outside guest RAM"); }
}
void done(unsigned event, bool value) { st8(0xd05fc8 + 8 * event, value); }

int enter_dive(unsigned heroine) {
    Cpu c{};
    c.r[4].w[0] = heroine;
    c.r[29].w[0] = 0x1800000;
    c.r[31].w[0] = 0x1000100;
    c.budget = 1000000;
    launched = -1;
    dive_entry_events(c, 0);
    check(c.pc == 0x1000100, "dive entry returned");
    check(c.r[2].sw[0] == launched, "selected EVD passed to script loader");
    return launched;
}

unsigned price(unsigned node) {
    Cpu c{};
    c.r[4].w[0] = node;
    c.r[5].w[0] = 0x1700000;  // price and description outputs
    c.r[6].w[0] = 0x1700010;
    c.r[29].w[0] = 0x1800000;
    c.r[31].w[0] = 0x1000100;
    c.budget = 1000000;
    node_price(c, 0);
    check(c.pc == 0x1000100, "node price lookup returned");
    return ld16(0x1700000);
}

int main(int argc, char** argv) {
    check(argc == 2, "ELF path required");
    load_story_elf(argv[1]);
    Cpu registry{};
    registry.r[29].w[0] = 0x1800000;
    registry.budget = 10000000;
    index_events(registry, 0);
    // Complete earlier unrelated events, isolating this late dive.
    for (unsigned id = 0; id < 818; ++id) done(id, true);
    for (unsigned id : {659u, 670u, 748u, 751u, 816u, 817u}) done(id, false);
    check(price(160) == 1150, "level-five home");
    done(816, true);
    check(price(161) == 1130, "shopping district");
    done(817, true);
    check(price(162) != 1220 && !admit(822, 27, 162), "school requires a guardian");

    for (unsigned first : {818u, 820u}) {
        Cpu writer{};
        writer.r[4].w[0] = 823;
        reset_event(writer, 0);
        done(first, true);
        const bool school = fixed || first == 820;
        check((price(162) == 1220) == school, "one guardian at the level-five school");
        check(price(156) != 1220, "level-four school never offers 822");
        check(admit(822, 27, 156) == (!fixed && first == 818),
              "retail Don Leon predicate alone points to the level-four school");
        check(!admit(823, 27, 165), "chapel waits for school completion");
        // Isolate the chapel from the independent school-node defect above.
        done(822, true);
        check(price(162) != 1220, "cannot repeat the paid school visit");
        check(price(165) == 2500 && ld16(0xa7a7cc) == (first == 818 ? 2 : 1),
              "authored one-ring chapel route and price");
        const unsigned missing = first == 818 ? 820 : 818, heroine = first == 818 ? 2 : 1;
        check(!admit(missing, 28, heroine), "guardians stay closed before the first chapel visit");
        writer.r[28].w[0] = 0x1808000;
        st32(writer.r[28].w[0] - 17056, first == 818 ? 0 : 1234);
        writer.r[17].w[0] = 823;
        record_start(writer, 0);
        check(!admit(missing, 28, heroine), "active or successful chapel visit stays closed");
        writer.r[19].w[0] = 0x1710000;
        writer.r[20].w[0] = 0;
        st32(0x1710000, 0x7ffff044); st32(0x1710004, 823); st32(0x1710008, 0);
        flag_command(writer);
        // Save all 38 sections, wipe the event history, then reload through the retail checksum.
        unsigned history = ld32(0x58ede8), size = ld32(0x58edec);
        check(history == 0xd05fc8 && size == 976 * 8, "event history save descriptor");
        Cpu card{};
        card.r[29].w[0] = 0x1850000;
        card.r[28].w[0] = 0x1808000;
        card.budget = 10000000;
        unsigned save_size = 0;
        for (unsigned i = 0; i < 38; ++i) save_size += ld32(0x58ed58 + i * 12 + 4);
        st32(card.r[28].w[0] - 30744, save_size);
        write_save(card, 0);
        check(card.r[2].w[0] == 0x1a00000, "retail save writer returned the allocated buffer");
        std::memset(g_ram + history, 0, size);
        card.r[4].w[0] = 0x1a00000;
        card.r[5].w[0] = save_size;
        read_save(card, 0);
        check(card.r[2].w[0] == 0, "retail save reader validated the checksum and restored the sections");
        check((enter_dive(heroine) == static_cast<int>(missing)) == fixed,
              "dive entry selects the missing ring after the failed chapel");
        check(!admit(first, 28, first == 818 ? 1 : 2), "first guardian cannot reward twice");
        const unsigned absent = first == 818 ? 659 : 748;
        const unsigned revived = first == 818 ? 670 : 751;
        done(absent, true);
        check(!admit(missing, 28, heroine) && admit(missing + 1, 28, heroine) == fixed,
              "missing guardian uses authored absence scene");
        done(revived, true);
        check(admit(missing, 28, heroine) == fixed && !admit(missing + 1, 28, heroine),
              "revived guardian offers the missing conversation");
        if (fixed) {
            done(missing, true);
            check(price(165) == 2500 && ld16(0xa7a7cc) == 0, "retry reaches the two-ring ending");
            done(missing, false);
        }
        done(absent, false); done(revived, false); done(822, false);
        const unsigned second = first == 818 ? 820 : 818;
        done(second, true);
        check(price(162) == 1220, "both orders with both guardians");
        done(822, true);
        check(price(165) == 2500 && ld16(0xa7a7cc) == 0, "two-ring chapel branch");
        done(823, true);
        check(!admit(822, 27, 162) && !admit(823, 27, 165), "completed visits stay consumed");
        done(823, false); done(822, false); done(second, false); done(first, false);
    }
}
"""
    run_fixture(tmp_path, cpp, elf)
