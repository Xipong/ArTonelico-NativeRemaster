#!/usr/bin/env python3
"""Reject retired entry points and ambiguous repository layout offline."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]

REQUIRED_ENTRYPOINTS = (
    'AGENTS.md',
    'README.md',
    'SOURCE-BUILD.md',
    'PROJECT_DIRECTION.md',
    'docs/README.md',
    'docs/PROJECT_MAP.md',
    'config/code-owners.json',
    'tools/locate.py',
)

REQUIRED_SCOPED_AGENTS = (
    '.github/AGENTS.md',
    'config/AGENTS.md',
    'docs/AGENTS.md',
    'game-data/AGENTS.md',
    'localization/AGENTS.md',
    'native/AGENTS.md',
    'native/hal/AGENTS.md',
    'tests/AGENTS.md',
    'tools/AGENTS.md',
    'upstream/runtime/AGENTS.md',
)

ALLOWED_ROOT_MARKDOWN = frozenset({
    'AGENTS.md',
    'NOTICES.md',
    'PROJECT_DIRECTION.md',
    'README.md',
    'SOURCE-BUILD.md',
})

# These paths had a supported-looking name after their implementation had been
# retired. Their history belongs to Git/PRs; recreating a stub would again make
# agents and contributors choose the wrong entry point.
RETIRED_PATHS = (
    'CHANGELOG.md',
    'README-launcher.md',
    'docs/build/native-subsystem-owners.md',
    'docs/build/source-bindings.md',
    'docs/rendering/scene/native-scanout-census.md',
    'docs/rendering/widescreen/battle-atlas-sampling.md',
    'upstream/runtime/.github/ISSUE_TEMPLATE/playtest.yml',
    'upstream/runtime/.github/workflows/ci.yml',
    'upstream/runtime/cmake/lowopt.cmake',
    'upstream/runtime/engine/include/at1/wgpu_scene_fan.hpp',
    'upstream/runtime/runtime/src/render/gpu/scene_authored_history.hpp',
    'upstream/runtime/scripts/bootstrap.ps1',
    'upstream/runtime/scripts/build_units.sh',
    'upstream/runtime/scripts/cxx.sh',
    'upstream/runtime/scripts/fetch_sdl2.sh',
    'upstream/runtime/scripts/gpu_profile.py',
    'upstream/runtime/scripts/hitches.py',
    'upstream/runtime/scripts/hwdiff.py',
    'upstream/runtime/scripts/hwjudge.py',
    'upstream/runtime/scripts/pack_compiler.ps1',
    'upstream/runtime/scripts/play.py',
    'upstream/runtime/scripts/portable.ps1',
    'upstream/runtime/scripts/replay.py',
    'upstream/runtime/scripts/setup.sh',
    'upstream/runtime/tests/build_fallback.py',
)


def repository_files(root: Path) -> set[str]:
    root = root.resolve()
    if (root / '.git').exists():
        names = subprocess.check_output(
            ['git', 'ls-files', '--cached', '--others', '--exclude-standard', '-z'],
            cwd=root,
        ).decode().split('\0')
        return {Path(name).as_posix() for name in names if name}

    # Contributor SOURCE has no Git metadata. It contains only the exported
    # source tree, but still ignore accidental local caches if this function is
    # used on another extracted copy.
    ignored = {'.git', '.cache', '__pycache__'}
    result = set()
    for path in root.rglob('*'):
        if not path.is_file():
            continue
        rel = path.relative_to(root)
        # Build outputs live at the root; docs/build is maintained source.
        if ignored.intersection(rel.parts) or rel.parts[0] in {'build', 'out'}:
            continue
        result.add(rel.as_posix())
    return result


def check(root: Path) -> list[str]:
    root = root.resolve()
    files = repository_files(root)
    errors = []

    for path in REQUIRED_ENTRYPOINTS:
        if path not in files:
            errors.append(f'missing canonical entry point: {path}')
    for path in REQUIRED_SCOPED_AGENTS:
        if path not in files:
            errors.append(f'missing scoped agent instructions: {path}')
    for path in RETIRED_PATHS:
        if path in files:
            errors.append(f'retired path returned: {path}')

    for path in sorted(files):
        candidate = Path(path)
        if len(candidate.parts) == 1 and candidate.suffix.lower() == '.md' and path not in ALLOWED_ROOT_MARKDOWN:
            errors.append(f'root documentation must live under docs/: {path}')
        if '.github' in candidate.parts and candidate.parts[0] != '.github':
            errors.append(f'nested automation is not supported: {path}')

    return errors


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args(argv)
    errors = check(args.root)
    for error in errors:
        print(error)
    print(f'{len(repository_files(args.root))} source files; {len(errors)} repository layout errors')
    return bool(errors)


if __name__ == '__main__':
    raise SystemExit(main())
