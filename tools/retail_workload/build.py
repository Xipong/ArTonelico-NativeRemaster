#!/usr/bin/env python3
"""Build the selected revision and its benchmark observer in a new worktree."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys

from overlay import HEADER, WORKER, gpu_owners, install, window_owners
from source_audio_overlay import SOURCE_AUDIO, SOURCE_AUDIO_HEADER, install as install_source_audio

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parents[1]
PLANE_PATCH = TOOLS / 'physical_planes.patch'
FONT_PATCH = TOOLS / 'freetype_labels.patch'
FONT_MODULE_PATCH = TOOLS / 'freetype_labels_font.patch'
FONT_MODULE = Path('native/ui/text/font.cpp')
FONT_OWNERS = [Path(name) for name in (
    'native/at1_font_raster.cpp', FONT_MODULE, 'upstream/runtime/host/main.cpp',
    'upstream/runtime/CMakeLists.txt')]
PLANE_OWNERS = [Path(name) for name in (
    'upstream/runtime/runtime/src/system.cpp', 'upstream/runtime/runtime/src/render/source/checkpoint.cpp',
    'upstream/runtime/runtime/src/render/gpu/gpu.hpp', 'upstream/runtime/runtime/src/render/gpu/display/capture.cpp')]

# A comparison may select a revision from before the source modules were split.
# The patch template stays applicable to that revision; its owners are resolved
# against the selected tree before either recording inputs or changing files.
QA_OWNER_HISTORY = {
    FONT_MODULE: Path('native/at1_ui_text.cpp'),
    Path('upstream/runtime/runtime/src/render/source/checkpoint.cpp'):
        Path('upstream/runtime/runtime/src/render/renderer.cpp'),
    Path('upstream/runtime/runtime/src/render/gpu/display/capture.cpp'):
        Path('upstream/runtime/runtime/src/render/gpu/native_surface_capture.inc'),
}


def qa_owner(tree, path):
    return path if (tree / path).is_file() else QA_OWNER_HISTORY.get(path, path)


def install_qa_patch(tree, patch):
    text = patch.read_text()
    if patch == PLANE_PATCH:
        capture = PLANE_OWNERS[-1]
        source = (tree / qa_owner(tree, capture)).read_text()
        if 'if(slot==1 && sources[index].omit_raw)' in source:
            text = text.replace('if(slot==1 && source.omit_raw)', 'if(slot==1 && sources[index].omit_raw)')
    if patch == FONT_PATCH and (tree / FONT_MODULE).is_file():
        # Font helpers now have their own TU, while their shared state has a
        # separate owner. Retain the old hunk only for historical comparisons.
        start = text.index('--- a/native/at1_ui_text.cpp\n')
        end = text.index('--- a/upstream/runtime/host/main.cpp\n', start)
        text = text[:start] + FONT_MODULE_PATCH.read_text() + text[end:]
    for current, previous in QA_OWNER_HISTORY.items():
        if (tree / current).is_file():
            text = text.replace(previous.as_posix(), current.as_posix())
    subprocess.run(['git', 'apply', '--check', '-'], input=text, text=True, cwd=tree, check=True)
    subprocess.run(['git', 'apply', '-'], input=text, text=True, cwd=tree, check=True)


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def tree_files(directory):
    return {p.relative_to(directory).as_posix(): sha256(p)
            for p in sorted(directory.rglob('*')) if p.is_file()}


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + '\n')


def renderer_archive(tree, sdk, target_dir, jobs):
    # Load the selected revision's builder even when comparing two revisions
    # in the same interpreter. Only the static archive is linked into ps2run.
    spec = importlib.util.spec_from_file_location('workload_vulkan', tree / 'tools/build_vulkan.py')
    vulkan = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(vulkan)
    sources = vulkan.source_binding(tree)
    if sdk is None:
        static = vulkan.build(project=tree, target_dir=target_dir, jobs=jobs)
        if vulkan.source_binding(tree) != sources:
            raise ValueError('Vulkan sources changed during the workload build')
        receipt = {'implementation': 'at1-vulkan', 'target': None, 'sources': sources,
                   'cargo_lock_sha256': sources['upstream/runtime/engine/vulkan/Cargo.lock'],
                   'library_sha256': sha256(static)}
    else:
        sdk = sdk.resolve()
        static = sdk / 'lib/libat1_vulkan.a'
        receipt = json.loads((sdk / 'build-receipt.json').read_text())
        if receipt['sources'] != sources:
            raise ValueError('Vulkan SDK was not built from the selected revision')
        if sha256(static) != receipt['library_sha256']:
            raise ValueError('Vulkan library differs from its native build receipt')
    return static, receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--repo', type=Path, default=REPO)
    parser.add_argument('--revision', required=True)
    parser.add_argument('--generated', type=Path, required=True, help='Prepared retail AOT sources and instrumentation receipts')
    parser.add_argument('--out', type=Path, required=True, help='New directory for the worktree, build and receipt')
    parser.add_argument('--vulkan-target-dir', type=Path, help='Shared Cargo cache (default: REPO/build/vulkan-target)')
    parser.add_argument('--sdk', type=Path, help='Existing native Vulkan SDK with a matching full source receipt')
    parser.add_argument('--sdl2-dir', type=Path, help='Directory containing SDL2Config.cmake, when outside the CMake search path')
    parser.add_argument('--software', action='store_true', help='Allow the software Vulkan adapter in the benchmark window')
    parser.add_argument('--physical-planes', action='store_true', help='Compile opt-in live RGBA8, R32 and D32 readback into this QA tree')
    parser.add_argument('--freetype-labels', action='store_true',
                        help='Rasterize bundled Japanese labels with FreeType in the Linux QA player')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    repo, out, generated = (p.resolve() for p in (args.repo, args.out, args.generated))
    if args.freetype_labels and sys.platform != 'linux':
        parser.error('--freetype-labels uses the Linux workload host')
    if args.jobs < 1 or not generated.is_dir() or not list(generated.glob('*.cpp')):
        parser.error('Provide generated retail C++ sources and a positive job count')
    out.mkdir(parents=True, exist_ok=False)
    tree, build = out / 'tree', out / 'build'
    revision = subprocess.check_output(['git', '-C', repo, 'rev-parse', '--verify',
                                        '--end-of-options', args.revision + '^{commit}'], text=True).strip()
    tree_sha = subprocess.check_output(['git','-C',repo,'rev-parse',revision + '^{tree}'], text=True).strip()
    subprocess.run(['git', '-C', repo, 'worktree', 'add', '--detach', tree, revision], check=True)
    owners = [*gpu_owners(tree), *window_owners(tree), SOURCE_AUDIO]
    if (tree / WORKER).is_file():
        owners.append(WORKER)
    if args.physical_planes:
        owners.extend(qa_owner(tree, path) for path in PLANE_OWNERS)
    if args.freetype_labels:
        owners.extend(qa_owner(tree, path) for path in FONT_OWNERS)
    patched = [*owners, HEADER, SOURCE_AUDIO_HEADER]
    original = {str(p): sha256(tree / p) for p in owners}
    install(tree, args.software)
    install_source_audio(tree)
    if args.physical_planes:
        install_qa_patch(tree, PLANE_PATCH)
    if args.freetype_labels:
        install_qa_patch(tree, FONT_PATCH)
    static, sdk_receipt = renderer_archive(tree, args.sdk, args.vulkan_target_dir or repo / 'build/vulkan-target', args.jobs)
    inputs = tree_files(generated)
    settings = ['-DCMAKE_BUILD_TYPE=Release', f'-DPS2_GENERATED={generated}', f'-DAT1_VULKAN_LIBRARY={static}']
    if args.sdl2_dir:
        settings.append(f'-DSDL2_DIR={args.sdl2_dir.resolve()}')
    subprocess.run(['cmake', '-S', tree / 'upstream/runtime', '-B', build, '-G', 'Ninja', *settings], check=True)
    subprocess.run(['cmake', '--build', build, '--target', 'ps2run', '--parallel', str(args.jobs)], check=True)
    if tree_files(generated) != inputs:
        raise ValueError('AOT inputs changed during the native build')
    if sha256(static) != sdk_receipt['library_sha256']:
        raise ValueError('Vulkan archive changed during the native build')
    exe = out / 'ps2run'
    shutil.copy2(build / 'ps2run', exe)
    embedded_cursors = (tree / 'upstream/runtime/cmake/embed-cursors.cmake').is_file()
    if not embedded_cursors:
        shutil.copytree(tree / 'assets/cursors', out / 'assets/cursors')
    fonts = tree / 'assets/fonts'
    if fonts.is_dir():
        shutil.copytree(fonts, out / 'assets/fonts')
    cache = (build / 'CMakeCache.txt').read_text()
    compiler = next(row.split('=', 1)[1] for row in cache.splitlines() if row.startswith('CMAKE_CXX_COMPILER:'))
    compiler_version = subprocess.check_output([compiler, '--version'], text=True).splitlines()[0]
    write_json(out / 'build-receipt.json', {
        'compiler_version': compiler_version,
        'source': revision, 'source_tree': tree_sha, 'binary': exe.name, 'binary_sha256': sha256(exe),
        'software_adapter_probe': args.software, 'cmake_settings': settings,
        'freetype_labels_patch': sha256(FONT_PATCH) if args.freetype_labels else None,
        'freetype_label_font_patch': sha256(FONT_MODULE_PATCH)
            if args.freetype_labels and (tree / FONT_MODULE).is_file() else None,
        'physical_planes_patch': sha256(PLANE_PATCH) if args.physical_planes else None,
        'cmake_cache_sha256': sha256(build / 'CMakeCache.txt'), 'vulkan_sdk': sdk_receipt,
        'original': original, 'instrumented': {str(p): sha256(tree / p) for p in patched},
        'observer': {name: sha256(TOOLS / name) for name in ('overlay.py', 'gpu_overlay.py', 'clock.hpp', 'source_audio_overlay.py', 'source_audio_clock.hpp')},
        'generated': inputs, 'cursor_assets': tree_files(tree / 'assets/cursors'),
        'cursor_storage': 'embedded' if embedded_cursors else 'loose',
        'font_assets': tree_files(out / 'assets/fonts'),
    })


if __name__ == '__main__':
    main()
