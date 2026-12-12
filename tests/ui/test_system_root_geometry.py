"""Native draw admission and exact pointer edges, without private data."""
from ui_component import ASAN, DEBUG, GC, HOST, RUNTIME, component


test_source_meter_geometry_maps_at_native_publication = component(
    'system_root_geometry', includes=('native', HOST, RUNTIME), timeout=90,
    flags=(*DEBUG, '-Wno-error=deprecated-declarations', *GC),
).test(environment=ASAN, expect=('PASS native page meter admission and exact fixed64 pointer geometry',))
