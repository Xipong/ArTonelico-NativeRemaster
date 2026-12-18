"""Source slices shared by the retail Items and Shop CPU fixtures."""
import hashlib
import re

PINS={'0005': '9a2848145c3ce5a766ab0fc6b18d6bd14f182d6f7cb443402f7e7c10e92e25f4', '0006': '940eb5b431238624181d2ab3bac34b643b38fd1a474b9cd58eb9a223fa06cb63', '0007': '6a42f9f9c206a73db10d302a24e70ab19ee553dd023444a0017cd3f0ad514dcc', '0008': '96b3b8e562ef843868ce30e038c567854266a5f0356b40022dc65a6c0d437d36', '0010': '634abf9c0b1ce179dc84736c1c1f9a7dcaf2262cb73a351585023e70f1450c61', '0071': 'eea6adf30f10041c0fb5c7f04641c263511e62f7d61b0fedc57a2bd2f63e067d'}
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
