"""Compare active room updates, geometry and script barriers against retail EE code."""
from field_probe import compare_field


def test_native_room_tick_actual_aot(tmp_path):
    compare_field(tmp_path, 'room_tick', {
        # A distinct group exposes each per-object tick to the independent work counter.
        'frame': [(0x1b0dcc, 0x1b0fc0)],
        'run': [
            (0x1b8ea0, 0x1b907c), (0x1bae6c, 0x1bb2f4), (0x1bd84c, 0x1bd8dc),
            (0x1c3710, 0x1c378c), (0x1c3dec, 0x1c3e1c),
            (0x1c4010, 0x1c4114), (0x1c48b4, 0x1c4914),
            (0x1c97f4, 0x1c98d0), (0x1cb170, 0x1cb1fc),
        ],
    }, 'room_boundary', 'room tick PASS')
