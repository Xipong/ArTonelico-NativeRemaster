"""Compare retail interaction selection and the installed source owner at the caller."""
from field_probe import compare_field


def test_native_field_interaction_actual_aot(tmp_path):
    # The selector's helpers and the real caller stay in the original program.
    # Only the selection call crosses to the installed resource owner.
    selector = (0x1c7934, 0x1c7c48)
    compare_field(tmp_path, 'field_interaction', {
        'run': [
            (0x19a100, 0x19a10c),
            (0x19c714, 0x19c740),
            (0x1af0a8, 0x1af104),
            (0x1b23a8, 0x1b23e4),
            (0x1b2df8, 0x1b2e38),
            (0x1b4ffc, 0x1b5034),
            (0x1c50c4, 0x1c50e4),
            selector,
            (0x1c7d64, 0x1c7fd0),
            (0x3cabc8, 0x3caf60),
            (0x3cb090, 0x3cb0a8),
            (0x3cd168, 0x3cd330),
        ],
        'caller': [(0x1c1138, 0x1c11ac)],
    }, 'interaction_call', 'field interaction PASS', installed_groups={'run': [selector]},
       installed_owner=b'ps2::at1_field_interaction::confirm(c);', timeout=120)
