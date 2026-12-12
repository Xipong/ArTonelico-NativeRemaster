"""Compare the actual projected record leaves with their native publications."""
from rendering.geometry.geometry_probe import record_cases
from retail_render_probe import load_stage

owner = load_stage('instrument_geometry_record_units')
probe, test_native_geometry_records = record_cases(
    'geometry_records', 'geometry record', owner.SPANS,
    ('geometry', 'resources', 'suspend', 'material', 'guards'), owner=owner,
)
