"""Execute the original field action entry with its production pickup guard."""
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def test_memorial_dialogue_precedes_soleil_stone_pickup(raw_aot, tmp_path):
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage

    elf = Path(os.environ['AT1_ELF'])
    image = ElfImage(elf.read_bytes())
    files = {path.name: path.read_bytes() for path in raw_aot.glob('unit_*.cpp')}
    owner = hooks.field_pickup_owner(files, image)
    original = files[owner].decode()
    native = hooks.instrument_field_pickup(files[owner]).decode()
    prefix = (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    # The first original service call is our action-entry boundary. Leave the
    # actual AOT prologue and the return-to-caller path intact in both variants.
    cpp = ('#include "at1_field_progression.hpp"\n' + prefix + r"""
unsigned calls;
void unit_002C(Cpu& c, unsigned, unsigned) {
    ++calls;
    c.pc = 0x1234;   // does not execute field animation or inventory services
}
""")
    for name, text in (('retail', original), ('candidate', native)):
        body = hooks.block(text, 0x1be81c, 0x1be850)
        cpp += f'void {name}(Cpu& c, unsigned depth) {{\n' + body + '}\n'
    actor_id, = struct.unpack('<H', image.read(0x8229f8, 2))
    pickup_payload = image.u32(0x822a1c)
    cpp += f"""
int main() {{
    constexpr unsigned actor=0x1000000, stack=0x1800000, caller=0x199c00;
    st16(actor+0xac,{actor_id});
    st32(actor+0xa4,{pickup_payload});
    st16(0xd088a0,0x291);
    const auto flag=[](unsigned e, unsigned v) {{st8(0xd05fc8+8*e,v);}};
    const auto attempt=[&](auto action,bool eligible) {{
        Cpu c{{}};c.pc=0x1be81c;c.r[31].d[0]=caller;c.r[29].d[0]=stack;
        c.r[4].d[0]=actor;c.r[2].d[0]=7;c.budget=1000;
        calls=0;
        action(c,0);
        check(calls==unsigned(eligible),"wrong retail action admission");
        if (!eligible) {{
            check(c.pc==caller && c.r[2].d[0]==0 && c.r[29].d[0]==stack,
                  "deferred action must return without entering the guest frame");
            check(ld8(0xd05fc8+8*391)==0 && ld32(actor+0xa4)=={pickup_payload},
                  "required event and pickup are not consumed by deferral");
        }}
    }};
    flag(390,1);
    attempt(retail,true);
    attempt(candidate,false);
    attempt(candidate,false);  // repeated action requests remain harmless
    flag(391,1);
    attempt(candidate,true);
    flag(391,0);
    st16(0xd088a0,0x290);
    attempt(candidate,true);
    st16(0xd088a0,0x291);
    st16(actor+0xac,{actor_id}+1);
    attempt(candidate,true);
    st16(actor+0xac,{actor_id});
    st32(actor+0xa4,{pickup_payload}+8);
    attempt(candidate,true);
    st32(actor+0xa4,{pickup_payload});
    flag(390,0);
    attempt(candidate,true);
    flag(390,1);flag(392,1);
    attempt(candidate,true);
}}
"""
    source, binary = tmp_path / 'field.cpp', tmp_path / 'field'
    source.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wno-attributes',
                    '-mavx2', '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)


def test_retail_craft_and_rest_progression(raw_aot, tmp_path):
    import re
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage

    elf = Path(os.environ['AT1_ELF'])
    files = {path.name: path.read_bytes() for path in raw_aot.glob('unit_*.cpp')}
    hooks.validate_story_event_order(files, ElfImage(elf.read_bytes()))
    event_unit = files[hooks.EVENT_VM_OWNER].decode()
    candidate = hooks.instrument_story_event_order(event_unit)
    prefix = (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    regions = [
        ('candidate', candidate, 0x1970b8, 0x1971bc),
        ('retail', event_unit, 0x1970b8, 0x1971bc),
        ('match_group', event_unit, 0x196fc0, 0x1970b8),
        ('match_conditions', event_unit, 0x196ef4, 0x196fc0),
        ('stock_condition', event_unit, 0x1963fc, 0x196ef4),
        ('candidate_condition', candidate, 0x1963fc, 0x196ef4),
        ('eligible', event_unit, 0x1963f4, 0x1963fc),
        ('present', files['unit_0021.cpp'].decode(), 0x186c88, 0x186cd8),
        ('event_valid', files['unit_0026.cpp'].decode(), 0x1985c8, 0x1985d0),
        ('mark_rest_pending', files['unit_0022.cpp'].decode(), 0x18ac4c, 0x18adb8),
        ('refresh_rest_row', files['unit_0089.cpp'].decode(), 0x32742c, 0x327678),
        ('next_rest_row', files['unit_007B.cpp'].decode(), 0x2ee268, 0x2ee310),
    ]
    fn = {lo: name for name, _, lo, _ in reversed(regions)}
    cpp = '#include "at1_field_progression.hpp"\n' + prefix
    cpp += 'void unexpected(Cpu&, unsigned) { throw std::runtime_error("unrelated retail service called"); }\n'
    cpp += ''.join(f'void {name}(Cpu&, unsigned);\n' for name, *_ in regions)
    fn[0x1963fc] = 'condition'
    cpp += '''
bool patched;
void condition(Cpu& c, unsigned depth) {
    (patched ? candidate_condition : stock_condition)(c, depth);
}
'''

    for name, unit, lo, hi in regions:
        # Keep the generated instructions. Link only actual callees exercised by
        # these authored rows; an unrelated service must not run in this fixture.
        fragment = hooks.block(unit, lo, hi)
        fragment = re.sub(r'unit_[0-9A-F]+\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = 0x([0-9A-F]+)u)',
                          lambda m: f'{fn.get(int(m[1], 16), "unexpected")}(c, depth + 1u)', fragment)
        if name.endswith('_condition'):
            # Real opcode-table lookup is in the slice; only redirect the AOT
            # target dispatch into the extracted function's local labels.
            labels = re.findall(r'^L_([0-9A-F]{8}):', fragment, re.M)
            dispatch = 'switch (t) {' + ''.join(
                f'case 0x{pc}u: goto L_{pc};' for pc in labels) + '}'
            fragment, jumps = re.subn(
                r'c.pc = t; if \(t - 0x00194000u .*?return dispatch\(c, 0u, depth\);',
                dispatch + ' return unexpected(c, depth);', fragment)
            assert jumps == 1
        if name == 'refresh_rest_row':
            # Run just the iteration for the actual Ocarina row.
            fragment = fragment.replace('L_0032763C:\n', 'L_0032763C:\n    return;\n', 1)
        cpp += f'void {name}(Cpu& c, unsigned depth) {{\n' + fragment + '}\n'

    cpp += r"""
int main(int argc, char **argv) {
    check(argc==2,"ELF path");
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()==9974324,"ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    constexpr unsigned owner=2, recipe=110, row=59, event_flags=0xd05fc8;
    constexpr unsigned stock=0xd26fb0+3*recipe, pending=0xd05cb0+8*row;
    const auto flag=[](unsigned e, bool done) {st8(event_flags+8*e,done);};
    const auto cpu=[] {Cpu c{}; c.r[29].w[0]=0x1800000;
                       c.r[31].w[0]=0x1000100; c.budget=100000; return c;};
    const auto event=[&](auto action,unsigned id,unsigned kind,unsigned item) {
        auto c=cpu(); c.r[4].w[0]=id; c.r[5].w[0]=kind; c.r[6].w[0]=item;
        patched=action==candidate; action(c,0);
        check(c.pc==0x1000100,"event admission must return to the original caller");
        return c.r[2].w[0];
    };
    const auto rest_row=[&](bool held) {
        st8(stock, held); st8(pending,0); st32(pending+4,0xffffffff);
        auto c=cpu(); c.r[15].w[0]=22; c.r[17].w[0]=row;
        c.r[18].w[0]=0x7359b0; c.r[20].w[0]=event_flags;
        refresh_rest_row(c,0);
        auto scan=cpu(); scan.r[4].w[0]=owner; next_rest_row(scan,0);
        return scan.r[2].sd[0];
    };
    st16(0xd043b0,1); st16(0xd04390,owner);
    check(event(retail,974,5,recipe)==1,"stock craft starts handoff too early");
    check(event(candidate,974,5,recipe)==0,"missing story request");
    check(rest_row(true)==-1 && ld8(stock)==1,"early recipe result remains in inventory");
    flag(973,true);
    check(rest_row(false)==-1,"no rest handoff without the item");
    check(rest_row(true)==row && ld16(0x7359b0+22*row+4)==975,
          "retail rest selector schedules the authored late handoff");
    check(event(candidate,974,5,recipe)==1,"normal immediate handoff is unchanged");
    check(event(candidate,974,5,recipe-1)==0,"unrelated recipe cannot start this scene");
    st16(0xd043b0,0);
    check(event(candidate,974,5,recipe)==0,"no immediate handoff when Misha is absent");
    st16(0xd043b0,1);
    flag(974,true);
    check(rest_row(true)==-1,"immediate handoff cannot be replayed via rest");
    flag(974,false); flag(975,true);
    check(rest_row(true)==-1 && event(candidate,974,5,recipe)==0,
          "late handoff cannot be repeated");

    for (bool aurica_first : {false,true}) {
        const unsigned intro=aurica_first ? 953 : 955;
        const unsigned first=aurica_first ? 954 : 956;
        const unsigned second_intro=aurica_first ? 858 : 857;
        const unsigned second=aurica_first ? 860 : 859;
        st16(0xd043b0,2); st16(0xd04390,1); st16(0xd04392,2);
        flag(609,true); flag(726,true); flag(intro,true);
        for (auto inn : {20u,4u,30u,38u}) {
            flag(second_intro,false);
            check(event(candidate,first,32,inn)==1 && event(candidate,second,32,inn)==0,
                  "first lesson retains original admission");
            flag(second_intro,true);
            check(event(retail,first,32,inn)==0 && event(retail,second,32,inn)==1,
                  "stock loses first installation after both introductions");
            check(event(candidate,first,32,inn)==1 && event(candidate,second,32,inn)==0,
                  "both ready still selects first lesson");
            flag(first,true);
            check(event(candidate,first,32,inn)==0 && event(candidate,second,32,inn)==1,
                  "first lesson stays consumed, second is next");
            flag(second,true);
            check(event(candidate,first,32,inn)==0 && event(candidate,second,32,inn)==0,
                  "both lessons remain once-only");
            flag(first,false); flag(second,false);
            st16(0xd043b0,1); st16(0xd04390,aurica_first ? 2 : 1);
            check(event(candidate,first,32,inn)==0,"do not admit the lesson without its heroine");
            st16(0xd043b0,2); st16(0xd04390,1);
            flag(aurica_first ? 955 : 953,true);
            check(event(candidate,first,32,inn)==0,"preserve the other first-intro exclusion");
            flag(aurica_first ? 955 : 953,false);
        }
        check(event(candidate,first,32,19)==0,"do not admit the lesson at non-inn locations");
        flag(intro,false); flag(second_intro,false);
    }

    // Level 5 deliberately contains separate one-ring and two-ring routes.
    // Keep both legitimate one-ring branches when touching event admission.
    flag(817,true);
    check(event(candidate,822,27,156)==0 && event(candidate,822,27,162)==0,
          "school scene requires at least one conversation");
    for (bool spoke_to_hama : {false,true}) {
        const auto report=spoke_to_hama ? 820u : 818u;
        const auto school=spoke_to_hama ? 162u : 156u;
        flag(report,true);
        check(event(candidate,822,27,school)==1,"one conversation permits school");
        flag(822,true);
        check(event(candidate,823,27,165)==1 &&
              ld16(0xa7a7cc)==(spoke_to_hama ? 1 : 2),
              "chapel uses authored one-ring branch");
        flag(822,false); flag(report,false);
    }
    flag(818,true); flag(820,true); flag(822,true);
    check(event(candidate,823,27,165)==1 && ld16(0xa7a7cc)==0,
          "chapel retains the separate two-ring branch");
}
"""
    source, binary = tmp_path / 'ocarina.cpp', tmp_path / 'ocarina'
    source.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wno-attributes',
                    '-mavx2', '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=60)
    subprocess.run([str(binary), str(elf)], check=True, timeout=10)


def test_tenba_scripted_return_keeps_only_valid_landing(raw_aot, tmp_path):
    import re
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage

    elf = Path(os.environ['AT1_ELF'])
    files = {path.name: path.read_bytes() for path in raw_aot.glob('unit_*.cpp')}
    hooks.validate_tenba_return(files, ElfImage(elf.read_bytes()))
    prefix = (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    cpp = '#include "at1_field_progression.hpp"\n' + prefix + r"""
constexpr unsigned grid = 0xd088a0, cells = 0x1900000, records = 0x1910000;
unsigned destination, wrong_map;
std::array<float, 3> placed;
void load_map(Cpu& c, unsigned) {
    destination = c.r[5].w[0]; // Host I/O boundary: install completed destination grid.
    st16(grid, wrong_map ? wrong_map : destination);
    c.pc = 0x19b548;
}
void place_actor(Cpu& c, unsigned) {
    check(c.r[4].w[0] == 0xd0ad50, "original player actor");
    placed = {std::bit_cast<float>(c.f[12]), std::bit_cast<float>(c.f[13]), std::bit_cast<float>(c.f[14])};
    c.pc = 0x19b584;
}
void camera(Cpu& c, unsigned) { c.pc = 0x19b5b0; }
void reset_actor(Cpu&, unsigned) { throw std::runtime_error("unexpected actor reset"); }
"""
    targets = {0x19e920: 'load_map', 0x1b6d94: 'place_actor', 0x19a28c: 'camera',
               0x1af234: 'reset_actor'}
    source = files[hooks.TENBA_RETURN_OWNER]
    for name, code in (('retail', source), ('candidate', hooks.instrument_tenba_return(source))):
        body = hooks.block(code.decode(), 0x19b518, 0x19b5c8)
        body, replacements = re.subn(
            r'unit_[0-9A-F]+\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = 0x([0-9A-F]+)u)',
            lambda m: f'{targets[int(m[1], 16)]}(c, depth + 1u)', body)
        assert replacements == 4
        cpp += f'void {name}(Cpu& c, unsigned depth) {{\n' + body + '}\n'

    cpp += r"""
int main(int argc, char **argv) {
    check(argc == 2, "ELF path");
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()==9974324, "ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    constexpr unsigned stream=0x1100000, index=277, stack=0x1800000;
    constexpr unsigned evd_words[]={0x7ffff0b3,8,0x7ffff0a7,0x7ffff092,260,0x7ffff084,185,385,0};
    for (unsigned i=0;i<9;++i) st32(stream+4*(index-3+i),evd_words[i]);
    // The exact cell geometry decoded by the retail loader for a witness
    // inside the EVD 81 trigger and the regular doorway return.
    st8(grid+2,48); st8(grid+3,64); st32(grid+12,cells);
    constexpr unsigned bad=cells+8*(42*48+13), good=cells+8*(38*48+18);
    st8(bad,1); st32(bad+4,records); st8(records,64);
    st8(good,1); st32(good+4,records+3);
    const auto attempt=[&](auto fn,unsigned caller=0x193570) {
        Cpu c{}; c.r[29].w[0]=stack;c.r[31].w[0]=caller;c.r[19].w[0]=stream;
        c.r[20].w[0]=index;c.r[4].w[0]=260;c.budget=1000;
        c.f[12]=std::bit_cast<unsigned>(13.5f); c.f[13]=std::bit_cast<unsigned>(42.5f);
        c.f[14]=std::bit_cast<unsigned>(0.f);
        fn(c,0);
        check(destination==260 && c.pc==caller && c.r[29].w[0]==stack,"unchanged map and return");
        return placed;
    };
    const std::array<float,3> carried{13.5f,42.5f,0}, saved{18.f,38.f,0};
    check(attempt(retail)==carried,"stock blindly carries blocked cell coordinates");
    check(attempt(candidate)==saved,"candidate uses the original reverse-doorway coordinates");
    check(attempt(candidate,0x19349c)==carried,"the other warp caller is not this EVD");
    st32(stream+4*index,0x7ffff093);
    check(attempt(candidate)==carried,"other commands are not repaired");
    st32(stream+4*index,0x7ffff092);
    wrong_map=261;
    check(attempt(candidate)==carried,"do not act on a non-destination grid");
    wrong_map=0;
    st8(good,2);
    check(attempt(candidate)==carried,"do not use an ambiguous return cell");
    st8(good,1); st8(records,0);
    check(attempt(candidate)==carried,"valid carried positions remain unchanged");
}
"""
    source, binary = tmp_path / 'tenba.cpp', tmp_path / 'tenba'
    source.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wno-attributes',
                    '-mavx2', '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=60)
    subprocess.run([str(binary), str(elf)], check=True, timeout=10)
