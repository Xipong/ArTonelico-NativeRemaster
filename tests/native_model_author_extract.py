"""Extract exact private AOT spans for a no-player HiP source qualification."""
from hashlib import sha256
from pathlib import Path
import re
import sys

PINS = {
    '000B': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
    '0013': '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2',
    '008A': '63b457cd709320491467f222e4b1a3130e812852436750a6e15ec3606f480b0d',
    '008D': '46abb7e92b6ceceedb507c0f23714fb57d11f68a04654c794a962810ada55872',
    '008E': 'd73ae8fc68d1a8660c10466b5370276ccb41071b6b29c0894ada163ef6dd21f5',
    '0090': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
}
SPANS = (
    ('original_camera','000B',0x12c8b8,0x12c970),
    ('original_camera_projection','0090',0x342450,0x342788),
    ('original_identity','0090',0x341f68,0x341f90),
    ('original_matrix_product','0090',0x341c70,0x341cb8),
    ('original_micro_record','008E',0x33b998,0x33b9b0),
    ('original_world','008E',0x339120,0x339220),
    ('original_shape','008D',0x337da0,0x337f60),
    ('observed_shape','observed',0x337da0,0x337f60),
    ('auto_shape','auto_shape',0x337da0,0x337f60),
    ('auto_load','auto_model',0x14f0b4,0x14f104),
    ('auto_ready','auto_model',0x14f4a0,0x14f4bc),
    ('auto_dispatch','auto_model',0x14fcac,0x14fccc),
    ('original_relocate','008A',0x32bc80,0x32bd50),
    ('original_relocate_node','008A',0x32bad0,0x32bc80),
    ('original_registry','008A',0x32b9f0,0x32bad0),
    ('original_mark','008A',0x32b9a0,0x32b9b8),
)


def write_aot(generated, elf, target):
    root = Path(__file__).resolve().parents[1]
    sys.path.insert(0, str(root / 'tools'))
    try:
        from instrument_native_model_author import instrument, HOOK, INCLUDE
        from instrument_native_model_author_units import transform
    finally:
        sys.path.pop(0)
    units = {unit: (generated / f'unit_{unit}.cpp').read_bytes() for unit in PINS}
    for unit, digest in PINS.items():
        assert sha256(units[unit]).hexdigest() == digest, f'raw AOT drift: {unit}'
    units['observed'] = instrument(units['008D'], elf)
    units['auto_shape'] = transform('unit_008D.cpp',units['008D'])
    units['auto_model'] = transform('unit_0013.cpp',units['0013'])
    assert units['observed'].removeprefix(INCLUDE.encode()).replace(HOOK.encode(), b'', 1) == units['008D']
    result = []
    for name, unit, start, end in SPANS:
        text = units[unit].decode('ascii')
        body = text[text.index(f'L_{start:08X}:\n'):text.index(f'L_{end:08X}:\n')]
        if name == 'auto_load':
            body += 'L_0014F104: c.pc=0x14f104; return;\n'
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'preview_call(c, \1);', body)
        # The real return branch is kept; private fixture begins with EE interrupts disabled.
        body = body.replace('[[clang::musttail]] return unit_0093(c, 11u, depth);',
                            'preview_call(c, 0x0034C158u); return;')
        assert 'depth' not in body
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        result.append(f'namespace {name} {{ using namespace ps2; void run(Cpu &c) {{\n{body}}} }}\n')
    (target / 'native_model_author_aot.inc').write_text(''.join(result))
