"""Source slices shared by the retail Items and Shop CPU fixtures."""
import hashlib
import re

PINS={'0005': 'c57575a64a36a92f154c7f7ac8b2134d7e0b88dec0757b88ad66507e329559ab', '0006': '50f1c8964fec9d215e70db8902eec60b4cb158f1274461fe0b610c40b1a599f3', '0007': 'b287b64c75753c1d531fd706fbaec24dc46261b036f03f46facc4c2024458fa5', '0008': '18fa3a66c61d46d842b3ff21275203371dbf7dafe9a5b08e617ded584f932b0b', '0010': '8d3fb15d364d2484fcfcf9eb6dba2612269f08b4c7e0741c514ba01f3197e8e1', '0071': 'fcfd461d37a1a32f6ef6a2d461ce0a9248f32bf7262331e2dff63760ceb04c00'}
def part(text,lo,hi):return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
def wrap(name,body,endpoint=''):
    labels=set(re.findall(r'^(L_[0-9A-F]+):',body+endpoint,re.M))
    missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
    traps=''.join(f'{l}:throw std::runtime_error("unselected native edge {l}");\n' for l in sorted(missing))
    return f'void {name}(Cpu &c,unsigned entry,unsigned depth){{\n{body}{endpoint}{traps}}}\n'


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
    confirm=part(a,0x11e830,0x11efbc).replace('    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));','    set32(c.r[15],fixture_operand);',1)
    mapping=part(src['0071'],0x2c4ca8,0x2c4cf0)
    pattern=r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    mapping, matches = re.subn(pattern, '{ c.pc=c.r[15].w[0];return; }', mapping)
    assert matches == 1, 'original Items dispatch seam drift'
    bodies=list_render_bodies(src)
    bodies+=wrap('mapping_native',mapping,'L_002C4EFC: c.pc=0x2c4efc;return;\nL_002C4ED4: c.pc=0x2c4ed4;return;\n')+wrap('input_native',confirm)
    return bodies
