"""Build the two-argument retail slices used by shop packet witnesses."""
from pathlib import Path


def fixture_slices(bodies):
    # These small wrappers omit the entry-ID parameter. Keep the original
    # return/callee/arguments, but do not require a same-signature tailcall.
    return bodies.replace('[[clang::musttail]] return unit_0006(', 'return unit_0006(')


def numeric_fixture(template: Path, bodies: str) -> str:
    # Production writes original GS packets and observes their native layout
    # beside each store. Sample the real return value once, not a replica of
    # its affine. The old packet-shaped assertions then run on the host view.
    for offset, reg in ((72, 14), (88, 17)):
        address = f'(c.r[19].w[0] + {offset}u)'
        xyz = f'c.r[{reg}].d[0]'
        call = f'ps2::at1_widescreen::session().party_number_xyz(c, {xyz})'
        store = f'st64({address}, {xyz});\n    '
        observer = store + f'(void){call};'
        assert bodies.count(observer) == 1, observer
        bodies = bodies.replace(observer, store + f'shop_layout::observe({address}, {xyz}, {call});')

    fixture = template.read_text()
    assert fixture.count('// PRODUCERS') == fixture.count('return out;') == 1
    support = template.with_name('shop_numeric_layout.hpp').read_text()
    return fixture.replace('// PRODUCERS', support + '\n' + fixture_slices(bodies)).replace(
        'return out;', 'return shop_layout::finish(record, value, buffer, out);')
