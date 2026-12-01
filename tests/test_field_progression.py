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


def test_ocarina_craft_and_original_rest_handoff(raw_aot, tmp_path):
    import re
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage

    elf = Path(os.environ['AT1_ELF'])
    files = {path.name: path.read_bytes() for path in raw_aot.glob('unit_*.cpp')}
    hooks.validate_ocarina_craft_event(files, ElfImage(elf.read_bytes()))
    event_unit = files[hooks.EVENT_VM_OWNER].decode()
    candidate = hooks.instrument_ocarina_craft_event(event_unit)
    prefix = (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    regions = [
        ('candidate', candidate, 0x1970b8, 0x1971bc),
        ('retail', event_unit, 0x1970b8, 0x1971bc),
        ('match_group', event_unit, 0x196fc0, 0x1970b8),
        ('match_conditions', event_unit, 0x196ef4, 0x196fc0),
        ('condition', event_unit, 0x1963fc, 0x196ef4),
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

    for name, unit, lo, hi in regions:
        # Keep the generated instructions. Link only actual callees exercised by
        # these authored rows; an unrelated service must not run in this fixture.
        fragment = hooks.block(unit, lo, hi)
        fragment = re.sub(r'unit_[0-9A-F]+\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = 0x([0-9A-F]+)u)',
                          lambda m: f'{fn.get(int(m[1], 16), "unexpected")}(c, depth + 1u)', fragment)
        if name == 'condition':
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
        action(c,0);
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
}
"""
    source, binary = tmp_path / 'ocarina.cpp', tmp_path / 'ocarina'
    source.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wno-attributes',
                    '-mavx2', '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=60)
    subprocess.run([str(binary), str(elf)], check=True, timeout=10)
