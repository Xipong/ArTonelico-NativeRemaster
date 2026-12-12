"""Production-instrumented retail strlen versus original AOT, no game run."""
from ee_leaf_fixture import compare_leaf, publish_report


def test_native_strlen_actual_aot_and_production_binding(tmp_path):
    result = compare_leaf(
        tmp_path, 'strings', 'strlen', 'length', (0x3d7064, 0x3d70dc, 0x3d7158, 0x3d7178), 0x3d71a0,
        mutations=(
            ('L_003D7178:\n', 'L_003D7178:\n    c.budget -= 1;\n'),
            ('case 256u: goto L_003D7158;', 'case 256u: goto L_003D70DC;'),
        ),
        elf_sha='5caecea699c285ad369bb815bbfcaf3aab9fbc7fccd436b8c3fcaad270a7e97f',
    )
    assert result['cases'] >= 480 and result['routed_cases'] >= 36
    assert result['ordered_reads_equal']
    publish_report('strings', result)
