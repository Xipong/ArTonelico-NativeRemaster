"""Source slices shared by the retail Items and Shop CPU fixtures."""
import hashlib
import re

PINS={'0005': '05bad67c33628e6bb4e625fa765e29fc7131f685f3c604f20919547c424755a8', '0006': '8539f286d4c17a571bd6477b5771731bc4df5846ba927c70502b7b46b6720e65', '0007': 'a7e35d84fc6f3eccc2f523aac20c06242fa34f31c38dd222d53d0fb545faecd4', '0008': '99e4664914f5371bc1ef7b85ccf6f7707712c9377708cf827c5bd4f9f98f5a61', '0010': '4af80ac8b551d8dcaa085c2fdcfc2f48b15c252545be0818b79d86353f7dca81', '0071': 'b9a2026f4998716ad673e0400a03c1b2e52b7651eb009ccfff2505414afd77f0'}
def part(text,lo,hi):return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
def wrap(name,body,endpoint=''):
    labels=set(re.findall(r'^(L_[0-9A-F]+):',body+endpoint,re.M))
    missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
    traps=''.join(f'{l}:throw std::runtime_error("unselected native edge {l}");\n' for l in sorted(missing))
    return f'void {name}(Cpu &c,unsigned entry,unsigned depth){{\n{body}{endpoint}{traps}}}\n'


def bind_selector_operand(body, expression, *, cancel=False):
    # Confirm (0x11e870) and Cancel (0x11e900) read the same folded address.
    # Match the following mask so another pad read cannot consume this pulse.
    mask = 0x4000 if cancel else 0x2000
    read = '    set32(c.r[15], ld32(0x00ADEA30u));'
    original = ('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);\n'
                f'{read}\n'
                f'    c.r[15].d[0] = c.r[15].d[0] & {mask}ull;\n')
    assert body.count(original) == 1, f'Expected one selector read before mask {mask:#x}'
    return body.replace(original, original.replace(read, f'    set32(c.r[15],{expression});'))


def list_render_bodies(src):
    """The same type-25 draw, row capture and selector setter serve Items and Recipe."""
    a,b,l=src['0007'],src['0005'],src['0010']
    prologue=part(b,0x116588,0x116608).split('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);')[0]
    geometry=prologue+'if(ld16(c.r[21].w[0]+12)!=25) throw std::runtime_error("not type25");goto L_00117D6C;\n'+part(b,0x117d6c,0x117e70)
    geometry=geometry.replace('L_00117E68:\n','L_00117E68:\n check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");\n')
    drawbody=part(l,0x142338,0x142730).replace('L_00142704:\n','L_00142704:\n check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");\n')
    bodies=wrap('draw_native',drawbody)+wrap('range_native',part(b,0x116420,0x1164b8))+wrap('tail_native',part(b,0x1163b0,0x116420))
    bodies+=wrap('geometry_native',geometry)+wrap('geometry_return','if(entry==76) goto L_00119030;\n'+part(src['0006'],0x118fe4,0x119060))
    bodies+=wrap('primitive_native',part(src['0008'],0x123b90,0x123bd8))+wrap('setter_native',part(l,0x142f00,0x142f84))+wrap('clamp_native',part(a,0x11f31c,0x11f3d0))
    return bodies


def original_list_bodies(elf, generated):
    assert hashlib.sha256(elf.read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    ), 'original Items ELF drift'
    src={u:(generated/f'unit_{u}.cpp').read_text() for u in PINS}
    for unit, text in src.items():
        assert hashlib.sha256(text.encode()).hexdigest() == PINS[unit], f'original Items unit {unit} drift'
    a=src['0007']
    confirm=bind_selector_operand(part(a,0x11e830,0x11efbc), 'fixture_operand')
    mapping=part(src['0071'],0x2c4ca8,0x2c4cf0)
    pattern=r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    mapping, matches = re.subn(pattern, '{ c.pc=c.r[15].w[0];return; }', mapping)
    assert matches == 1, 'original Items dispatch seam drift'
    bodies=list_render_bodies(src)
    bodies+=wrap('mapping_native',mapping,'L_002C4EFC: c.pc=0x2c4efc;return;\nL_002C4ED4: c.pc=0x2c4ed4;return;\n')+wrap('input_native',confirm)
    return bodies
