"""Private exact retail Shape/SDK source extraction, reusable by model fixture."""
import hashlib
from pathlib import Path
import re

UNIT_SHA256 = {'008E': '81e984faa9eac86f048972f8658af417b5ea5cc0a2211b50c0afc5037f5681cf', '008D': '6c1863adeb356ee01f560f1993ef8bf1820401632d681312482bfcc8c8729ccf', '008B': 'b624b6b26f888272961d1af1e91ca068cf72b09dcea94035b9a928ac94e84aec'}
SPANS = [('shape_callback', '008E', 3375992, 3376672), ('shape_packets', '008D', 3374496, 3374944), ('micro_record', '008E', 3389848, 3389872), ('upload', '008B', 3337656, 3338112), ('call_packet', '008B', 3338112, 3338472), ('gif_packet', '008B', 3340048, 3340336), ('upload_count', '008B', 3341080, 3341256)]
SPANS += [
    ('source_capacity','008D',0x3370e8,0x337158),
    ('source_reset','008D',0x337110,0x337158),
    ('source_check','008D',0x337158,0x337180),
    ('source_available','008D',0x337180,0x3371c0),
    ('source_input','008D',0x3371d0,0x337248),
    ('source_output','008D',0x337248,0x3372c0),
    ('source_batches','008D',0x337710,0x3379b8),
]

def shape_function_bodies(generated):
    texts = {u: (Path(generated) / f'unit_{u}.cpp').read_text() for u in UNIT_SHA256}
    for u, digest in UNIT_SHA256.items():
        assert hashlib.sha256(texts[u].encode()).hexdigest() == digest
    result = []
    for name, unit, start, end in SPANS:
        text = texts[unit]
        body = text[text.index(f'L_{start:08X}:\n'):text.index(f'L_{end:08X}:\n')]
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}', r'shape_call(c, \1);', body)
        if name=='source_batches':
            # Preserve the exact retail indexed branches without requiring a
            # complete private game unit in this existing CPU fixture.
            indirect='    { const std::uint32_t t = c.r[4].w[0];  c.pc = t; if (t - 0x00334000u < 16384u) { entry = entries_008D[(t - 0x00334000u) >> 2]; if (entry) goto dispatch_entry; } [[clang::musttail]] return dispatch(c, 0u, depth); }'
            targets=((0x337778,0x337780,0x3377a0),(0x337954,0x33795c,0x337964))
            assert body.count(indirect)==2
            for jumps in targets:
                switch='    switch(c.r[4].w[0]) {'+''.join(f'case 0x{pc:x}: goto L_{pc:08X};' for pc in jumps)+'default: throw std::runtime_error("source batch dispatch drift");}'
                body=body.replace(indirect,switch,1)
        result.append((name, body))
    from instrument_authored_effect_units import graph_unit
    changed=graph_unit('unit_008E.cpp',texts['008E'])
    body=changed[changed.index('L_00338378:\n'):changed.index('L_00338620:\n')]
    body=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',r'resident_call(c, \1);',body)
    body=body.replace('if(depth<kMaxDepth) unit_008D(c,274u,depth+1u); else {c.pc=0x337da0;return;}','resident_call(c,0x337da0);')
    result.append(('resident_callback', body))
    return result


def write_shape_aot(generated, destination):
    # Other private fixtures keep their original, single-include definition form.
    result = []
    for name, body in shape_function_bodies(generated):
        space = '' if name == 'resident_callback' else ' '
        result.append('namespace ' + name + ' {' + space + 'using namespace ps2; void run(Cpu &c) {\n' + body + '} }\n')
    Path(destination).write_text(''.join(result))
