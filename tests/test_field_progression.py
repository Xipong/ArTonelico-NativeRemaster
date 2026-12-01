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
