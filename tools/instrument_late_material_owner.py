"""Private late-reader extension for instrument_pipe_material_census.py.

Observe actual EE descriptor copies and the real GIF TEX0 callback. Only the
private overlay touches queue/GIF/memory; it changes no packet or GS state.
"""
from bisect import bisect_right
from pathlib import Path
import re
from struct import pack

from instrument_effect_asset_units import authenticate_elf
from instrument_material_origin_census import insert

RT = 'upstream/runtime/runtime/'
GIF = RT+'src/gs/gif.cpp'
QUEUE = RT+'src/gs/queue.cpp'
MEM = RT+'include/ps2/memory.hpp'
DMAC = RT+'src/dmac.cpp'
HEADER = '#include "at1_late_material_owner.hpp"\n'
LABEL = re.compile(r'^L_([0-9A-F]{8}):\n', re.M)
COPY = re.compile(r'    c\.r\[(\d+)\]\.d\[0\] = ld64\(\(c\.r\[(\d+)\]\.w\[0\] \+ 32u\)\);\n'
                  r'    st64\(\(c\.r\[(\d+)\]\.w\[0\] \+ (\d+)u\), c\.r\[\1\]\.d\[0\]\);')
# Audited adjacent LD d+0x20 / SD pairs. This is a coverage boundary, not
# producer admission: the runtime still checks d against the descriptor table.
# Leave 0005/0006/0007 to the downstream texture-label guard.
SITES = {
    '0003': (0x10f93c, 0x10fbe4, 0x10fee8),
    '0004': (0x1101dc, 0x110b7c, 0x111560, 0x1115b0, 0x111968, 0x111c54, 0x111e80, 0x1121f8, 0x1123d0),

    '0008': (0x1204fc, 0x1206ec, 0x120978, 0x120c38),
    '0009': (0x1267c4, 0x126af0, 0x127f3c),
    '000A': (0x128240, 0x1285f4),
    '000B': (0x12cfb4,),
    '000D': (0x135f18, 0x1360d8, 0x1373e4, 0x137994, 0x137d3c),
    '0015': (0x156044, 0x156368, 0x1565f8, 0x15682c, 0x156a88, 0x156cc0, 0x156eec,
             0x15712c, 0x15730c, 0x157538, 0x157884, 0x157c40, 0x157e70),
    '0017': (0x15c2b0, 0x15c9f4, 0x15d0f8, 0x15d7bc, 0x15df58),
    '0018': (0x1624f0, 0x1626bc),
    '001A': (0x1697b8, 0x16be6c),
    '0020': (0x181ce8, 0x181ef4, 0x18201c, 0x182dec),
    '0032': (0x1cbeb8,),
    '0033': (0x1cc078, 0x1cce4c),
    '007C': (0x2f2f48,),
    '0081': (0x3068f8, 0x306d18),
}


def unit_sites(code, image, pins):
    labels = list(LABEL.finditer(code))
    begins = [m.start() for m in labels]
    result = {}
    for match in COPY.finditer(code):
        i = bisect_right(begins, match.start())-1
        if not 0 <= i < len(labels)-1:
            raise ValueError('late material copy outside reviewed AOT labels')
        lo, hi = (int(labels[j][1],16) for j in (i,i+1))
        v, s, d, off = map(int, match.groups())
        # Do not select reads by current values or by a similar generated label.
        # The retail ELF must have the same instructions between these labels.
        instr = pack('<II', (0x37<<26) | (s<<21) | (v<<16) | 32,
                     (0x3f<<26) | (d<<21) | (v<<16) | off)
        span = image.read(lo,hi-lo)
        pcs = [lo+i for i in range(0,len(span)-7,4) if span[i:i+8] == instr]
        if len(pcs) != 1 or pcs[0] in result:
            raise ValueError(f'late material source operand drift at {lo:#x}')
        result[pcs[0]] = match
    if tuple(sorted(result)) != pins:
        raise ValueError('late material AOT site inventory drift')
    return result


def instrument_unit(text, image, pins):
    for pc, m in sorted(unit_sites(text,image,pins).items(), key=lambda x:x[1].start(), reverse=True):
        v, s, d, off = m.groups()
        before, after = m.span()
        text = text[:before] + (f'    {{ const auto at1_bound_desc = c.r[{s}].w[0];\n' + m[0] + '\n'
            f'    ps2::at1_pipe_material_census::observe_material(c,0x{pc+4:X}u,at1_bound_desc,'
            f'c.r[{d}].w[0]+{off}u,c.r[{v}].d[0]); }}') + text[after:]
    return '#include "at1_pipe_material_census.hpp"\n' + text


def augment(source: Path, elf: bytes, files: dict):
    image = authenticate_elf(elf)
    # Existing compose pass has validated its actual AOT predecessors. Observe
    # its final outputs, without inverse-editing the source of any other hook.
    collected = {}
    for unit, pins in SITES.items():
        name = f'unit_{unit}.cpp'
        path = source / name
        if path.is_symlink() or not path.is_file():
            raise ValueError(f'late material AOT unit missing or symlinked: {name}')
        before = path.read_bytes()
        original, current = files.get(name,(before,before))
        if original != before:
            raise ValueError(f'late material AOT predecessor drift: {name}')
        collected[name] = (before,instrument_unit(current.decode('ascii'),image,pins).encode('ascii'))
    files.update(collected)


def inputs(root):
    version = {}
    for name in (GIF, QUEUE, MEM, DMAC):
        text = (root/name).read_text(encoding='utf-8')
        if HEADER in text:
            raise ValueError(f'late material owner already staged: {name}')
        version[name] = text
    gif = insert(version[GIF], '#include "gif.hpp"\n', HEADER+'#include "ps2/at1_tail_trace.hpp"\n')
    gif = insert(gif, '    for (std::uint32_t i = 0; i < qwc; ++i) {\n        Reg128 q;\n', '''    const auto marker = ps2::tail_trace::source_frame;
    const bool material_owner = at1_late_material_owner::near_window(marker);
    const auto texture_word = [&](auto *at, auto reg, auto value) {
        at1_late_material_owner::tex0(unsigned(sink.path),at,reg,value,marker);
    };
''', before=True)
    gif = insert(gif, '                sink.packed_run(data + static_cast<std::size_t>(i) * 16, n, regs, nreg, reg);\n', '''                if (material_owner) for (unsigned j=0; j<n; ++j) {
                    const auto d=unsigned((regs>>(4*((reg+j)%nreg)))&15u);
                    if (d!=6 && d!=7) continue;
                    const auto *at=data+std::size_t(i+j)*16;
                    texture_word(at,d,load<std::uint64_t>(at));
                }
''', before=True)
    gif = insert(gif, '                sink.packed(static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu, q);\n', '''                if (material_owner) {
                    const auto d=unsigned((regs>>(reg*4))&15u);
                    texture_word(data+std::size_t(i)*16,d==14 ? unsigned(q.d[1]&255u) : d,q.d[0]);
                }
''', before=True)
    gif = insert(gif, '                if constexpr (requires { sink.reglist_at(reg,q.d[half],data); })\n', '''                if (material_owner) texture_word(data+std::size_t(i)*16+half*8,reg,q.d[half]);
''', before=True)
    queue = insert(version[QUEUE], '#include "queue.hpp"\n', HEADER+'#include "ps2/system.hpp"\n#include "ps2/memory.hpp"\n')
    queue = insert(queue, '    write_ = head + need;\n', '''    if (header.type == kGif && (header.arg0 == 3 || header.arg0 == 2) && at1_late_material_owner::windows().a.first) {
        const bool ee = role() == Role::Emulation;
        const auto payload = std::min(ring_bytes,header.arg1*16u);
        at1_late_material_owner::copy({this,head},data,payload,g_ram,g_spr,ee ? frame_count() : 0,ee);
    }
''', before=True)
    queue = insert(queue, '                payload = spilled_;\n            }\n', '''            if (header.type == kGif && header.arg0 <= 3 && header.arg1 <= header.bytes/16)
                at1_late_material_owner::peek({this,read_},payload,header.arg1*16);
''')
    queue = insert(queue, 'void Ring::pop(const Header &header) {\n', '    if (header.type == kGif) at1_late_material_owner::pop();\n')
    mem = insert(version[MEM], '#include "scene_registry_revision.hpp"\n', HEADER)
    mem = insert(mem, '    scene_registry_revision::written(a, bytes);\n', '    at1_late_material_owner::written(a,bytes);\n')
    dma = insert(version[DMAC], '#include "dmac.hpp"\n', HEADER)
    dma = insert(dma, '        scratch_revision::written(address & (kScratchpadSize - 1),16);\n',
                 '        at1_late_material_owner::written(kScratchpadBase+(address&(kScratchpadSize-1)),16);\n')
    dma = insert(dma, '    scene_registry_revision::written(address & (kRamSize - 16),16);\n',
                 '    at1_late_material_owner::written(address&(kRamSize-16),16);\n')
    dma = insert(dma, '            scratch_revision::written(offset,16);\n',
                 '            at1_late_material_owner::written(kScratchpadBase+offset,16);\n')
    return {name:(version[name], changed) for name, changed in ((GIF,gif),(QUEUE,queue),(MEM,mem),(DMAC,dma))}
