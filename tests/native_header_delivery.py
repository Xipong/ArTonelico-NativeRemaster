"""Exercise SOURCE delivery without prescribing source ownership or CMake text.

The exporter selects the files. A consumer then resolves its real includes from
that relocated payload, with no include path back into the working checkout.
Behavioral harnesses may also link sources from ``source_export()`` directly.
"""
from __future__ import annotations

import atexit
from functools import lru_cache
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

import pytest

ROOT = Path(__file__).resolve().parents[1]


@lru_cache(maxsize=1)
def source_export() -> Path:
    spec = importlib.util.spec_from_file_location(
        "_behavioral_source_export", ROOT / "tools/package_port.py")
    package = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(package)
    payload = package.Payload()
    package.add_project_sources(payload, ROOT)
    runtime = ROOT / "upstream/runtime"
    temporary = tempfile.TemporaryDirectory(prefix="at1-delivered-sources-")
    atexit.register(temporary.cleanup)
    workspace = Path(temporary.name)
    # A worktree under test may contain reviewed edits. Bind those exact bytes
    # through the exporter's normal admission path, just as a SOURCE build does.
    binding = workspace / "runtime-binding.json"
    binding.write_text(json.dumps(package.build_helper().source_tree_binding().capture(runtime)))
    identity = package.build_helper().source_identity(runtime, binding)
    package.add_source_tree(payload, runtime, identity, "upstream/runtime")
    destination = workspace / "source"
    for name, value in payload.files.items():
        path = destination / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(value, Path):
            shutil.copyfile(value, path)
        else:
            path.write_bytes(value)
    return destination


def include_flags(project: Path) -> list[str]:
    runtime = project / "upstream/runtime"
    return ["-I" + str(path) for path in (
        project / "native", project / "src", runtime / "runtime/include",
        runtime / "runtime/src", runtime / "runtime/src/render/gpu",
        runtime / "host", runtime / "engine", runtime / "engine/include",
        runtime / "core/runtime/include", runtime / "core/engine/include",
        runtime / "core/runtime/src", runtime / "core/runtime/src/render/gpu",
        runtime / "core/host", runtime / "core/engine/vulkan/include",
    )]


def check_resource_header(name: str) -> None:
    """Check that a delivered native consumer can resolve its dependencies.

    This is a delivery check, not a runtime result or a requirement that the
    header lives in a particular directory, profile, or translation unit.
    """
    project = source_export()
    candidates = [p for p in project.rglob(name)
                  if p.is_file() and "tests" not in p.relative_to(project).parts]
    assert candidates, f"SOURCE export omitted consumer {name}"
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler or not shutil.which(compiler[0]):
        pytest.skip("C++ preprocessor unavailable for exported dependency check")
    # Preprocessing follows conditional includes and compiler lookup rules.
    result = subprocess.run(
        [*compiler, "-std=c++23", "-E", "-x", "c++", *include_flags(project),
         str(candidates[0]), "-o", os.devnull],
        cwd=project, capture_output=True, text=True, timeout=120,
    )
    assert result.returncode == 0, result.stdout + result.stderr
