"""Run the remaining record writers through their actual retail AOT bodies."""
from rendering.geometry.geometry_probe import record_cases

probe, test_native_screen_records = record_cases(
    'screen_records', 'screen record',
    {'unit_0004.cpp': ((0x1104e8, 0x11074c), (0x111b00, 0x111d2c)),
     'unit_0008.cpp': ((0x123068, 0x1231a8), (0x123408, 0x123550))},
    ('geometry', 'resources', 'suspend', 'guards', 'viewport-gradient'),
)
