"""Read-only provider header follows existing resource source closure."""
from pathlib import Path
import runpy

ROOT=Path(__file__).resolve().parents[1]
def test_provider_mirror_and_source_receipt_inputs():
    name='at1_resource_provider.hpp'
    assert (ROOT/'native'/name).read_bytes()==(ROOT/'upstream/runtime/runtime/include'/name).read_bytes()
    build = runpy.run_path(str(ROOT/'tools/build_windows.py'))
    assert 'native/'+name in build['resource_profile'](ROOT).BUILD_INPUTS


def test_provider_build_and_package_delivery():
    name = 'at1_resource_provider.hpp'
    build = runpy.run_path(str(ROOT/'tools/build_windows.py'))
    assert build['SLICE_NATIVE_SOURCES']['native/'+name] == 'runtime/include/'+name
    package = runpy.run_path(str(ROOT/'tools/package_port.py'))
    assert name in package['SLICE_NATIVE_FILES']
