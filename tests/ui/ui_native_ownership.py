"""Use the PLAYER build's source-owner check for UI adapters."""

import importlib.util
from pathlib import Path


def assert_direct_native_sources(project: Path, *filenames: str) -> None:
    spec = importlib.util.spec_from_file_location(
        '_ui_native_sources', project / 'tools/native_sources.py')
    assert spec is not None and spec.loader is not None
    owner = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(owner)
    runtime = project / 'upstream/runtime'
    cmake = (runtime / 'CMakeLists.txt').read_text()
    sources = owner.package_native_sources()
    for name in filenames:
        public = f'native/{name}'
        assert sources[public] == public
        assert owner.direct_native_source(project, runtime, cmake, public) == project / public