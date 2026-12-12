"""Production-instrumented retail memset versus original AOT, no game run."""
from ee_leaf_fixture import compare_leaf, publish_report


def test_native_memset_actual_aot_and_production_binding(tmp_path):
    result = compare_leaf(
        tmp_path, 'memory', 'memset', 'fill', (0x3d5b7c, 0x3d5bb8, 0x3d5bdc, 0x3d5c18), 0x3d5c40,
        mutations=(
            ('L_003D5BB8:\n', 'L_003D5BB8:\n    c.budget -= 1;\n'),
            ('case 160u: goto L_003D5BDC;', 'case 160u: goto L_003D5BB8;'),
        ),
        elf_sha='09c7829fb0e061976495f53e07fa77cde5f74607c3657deb18319097cf4a51be',
    )
    assert result['cases'] >= 289 and result['routed_cases'] >= 40
    assert result['ordered_effects_equal']
    publish_report('memory', result)
