"""Assert the build, AOT resource producer and exporter agree on one header."""
import hashlib
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]


def check_resource_header(name):
    build = runpy.run_path(str(ROOT / 'tools/build_windows.py'))
    package = runpy.run_path(str(ROOT / 'tools/package_port.py'))
    public = 'native/' + name
    staged = build['SLICE_NATIVE_SOURCES'][public]
    assert staged == 'runtime/include/' + name
    data = (ROOT / public).read_bytes()
    assert (ROOT / 'upstream/runtime' / staged).read_bytes() == data
    sources = build['resource_profile'](ROOT).adapter_sources(ROOT)
    assert sources[public] == hashlib.sha256(data).hexdigest()
    assert name in package['SLICE_NATIVE_FILES']
    assert package['archive_slice_adapters']('resource', sources, {}, ())[public] == sources[public]
