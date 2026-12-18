"""Exercise display/menu callback leaves from their authenticated raw AOT."""
from rendering.geometry.geometry_probe import record_cases

probe, test_native_callback_screen = record_cases(
    'callback_screen', 'callback screen',
    {'unit_0004.cpp': ((0x110080, 0x1102f4), (0x1115e8, 0x1116b8), (0x1116b8, 0x111788))},
    ('geometry', 'resources', 'suspend', 'guards'), callback=True,
)
