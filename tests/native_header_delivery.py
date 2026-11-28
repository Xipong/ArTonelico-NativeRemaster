"""Assert the build, AOT resource producer and exporter agree on one header."""
import hashlib
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]


def check_resource_header(name):
    build = runpy.run_path(str(ROOT / 'tools/build_windows.py'))
    package = runpy.run_path(str(ROOT / 'tools/package_port.py'))
    public = 'native/' + name
    staged = build['_NATIVE_SOURCES'].package_native_sources()[public]
    data = (ROOT / public).read_bytes()
    runtime = ROOT / 'upstream/runtime'
    if staged == public:
        assert not (runtime / 'runtime/include' / name).exists()
        assert build['_NATIVE_SOURCES'].direct_native_source(ROOT, runtime,
            (runtime / 'CMakeLists.txt').read_text(), public) == ROOT / public
    else:
        assert staged == 'runtime/include/' + name
        assert (runtime / staged).read_bytes() == data
    profile = build['resource_profile'](ROOT)
    sources = profile.adapter_sources(ROOT)
    assert sources[public] == hashlib.sha256(data).hexdigest()
    if public in profile.build_inputs(ROOT):
        # verify_native_profile includes explicit resource inputs separately
        # from the optional adapter roster.
        extra = (public,)
    else:
        assert name in package['SLICE_NATIVE_FILES']
        extra = ()
    assert package['archive_slice_adapters']('resource', sources, {}, extra)[public] == sources[public]
