"""Resume the recorded C: CMake plan after validating its archive and staged source bytes."""

import argparse
import json
from pathlib import Path
from runpy import run_path
import shutil
import subprocess


WSL = Path(r'\\wsl.localhost\Ubuntu-24.04')


def windows(path):
    if path.startswith('/mnt/c/'):
        return Path('C:/' + path.removeprefix('/mnt/c/'))
    if path.startswith('/home/'):
        return WSL / path.lstrip('/')
    raise ValueError(f'Unsupported recorded path {path!r}')


def require(condition, label):
    if not condition:
        raise ValueError(label)


def resume(run, prior, project, marker):
    script = project / 'tools/build_windows.py'
    builder = run_path(str(script))
    binding, digest = builder['file_binding'], builder['digest']
    stopped = run / 'out/build-receipt.json'
    before = prior / 'build-receipt.json'
    plan_receipt = json.loads(stopped.read_text(encoding='utf-8'))
    library_receipt = json.loads(before.read_text(encoding='utf-8'))
    require(plan_receipt['status'] == 'failed' and plan_receipt['error'] == 'compiler path drift',
            'This continuation is only for the recorded compiler-path comparison')
    require(library_receipt['status'] == 'built' and library_receipt['platform'] == plan_receipt['platform'] == 'windows-x64',
            'The archive and plan must be bound Windows x64 builds')
    for key in ('compiler_sha256', 'compiler_target', 'elf_sha256', 'bootstrap_entries', 'game_inputs', 'game_compile'):
        require(plan_receipt[key] == library_receipt[key], f'Archive restriction failed: {key}')
    require(plan_receipt['optimization']['identity'] == library_receipt['optimization']['identity'], 'Optimization mismatch')
    require(library_receipt['runtime_revision'] == library_receipt['runtime_source']['revision'], 'Invalid archive origin')
    require(plan_receipt['runtime_revision'] == plan_receipt['runtime_source']['revision'], 'Invalid staged revision')

    args = plan_receipt['mapped_configure']
    definitions = dict(arg[2:].split('=', 1) for arg in args if arg.startswith('-D'))
    compiler = Path(definitions['CMAKE_CXX_COMPILER'])
    require(compiler == windows(library_receipt['compiler']), 'CMake did not select the original canonical compiler path')
    target = subprocess.check_output([str(compiler), '-dumpmachine'], text=True).strip()
    require(target == plan_receipt['compiler_target'], 'Compiler target changed')
    require(digest(compiler) == plan_receipt['compiler_sha256'], 'Compiler bytes changed')
    hal = Path(definitions['AT1_HAL_LIBRARY'])
    hal_receipt = plan_receipt['graphics']['library']
    require(binding(hal) == {key: hal_receipt[key] for key in ('size', 'sha256')}, 'HAL binding mismatch')
    elf = windows(plan_receipt['elf'])
    require(digest(elf) == plan_receipt['elf_sha256'], 'Game ELF binding mismatch')
    require({name: hex(value) for name, value in builder['bootstrap_entries'](elf).items()} == plan_receipt['bootstrap_entries'],
            'ELF bootstrap changed')
    runtime = Path(args[args.index('-S') + 1])
    native = Path(definitions['AT1_NATIVE_SOURCE_DIR'])
    generated = Path(definitions['PS2_GENERATED'])
    common = runtime.parent.parent
    original_plan = run / 'obj/plan'
    for name, expected in plan_receipt['game_compile_plan'].items():
        require(binding(original_plan / name) == expected, f'Recorded plan changed: {name}')
    compile_inputs = (definitions['PS2_GENERATED'], (runtime / 'runtime/include').as_posix(),
                      definitions['CMAKE_CXX_COMPILER'], target)
    bind_plan = builder['game_compile_commands']
    require(bind_plan(original_plan, *compile_inputs, native_windows=native.as_posix()) == library_receipt['game_compile'],
            'Canonical CMake inputs differ from the archive compiler contract')

    def check_sources():
        for name, expected in plan_receipt['runtime_source']['source_files'].items():
            require(digest(runtime / name) == expected, f'Staged runtime mismatch: {name}')
        for name, expected in plan_receipt['canonical_native_sources'].items():
            require(digest(common / name) == expected, f'Staged native source mismatch: {name}')
        for name, expected in plan_receipt['entrypoint_source_files'].items():
            owner = project if name.startswith('tools/') else common
            require(digest(owner / name) == expected, f'Entrypoint source mismatch: {name}')
        inputs = builder['game_inputs'](generated, runtime, native_root=native)
        require(inputs == library_receipt['game_inputs'], 'Generated files or their compile-time header closure changed')

    check_sources()
    work = run / 'resumed-runtime'
    work.mkdir(exist_ok=True)
    archive = run / 'out/validated-libps2game.a'
    if not archive.exists():
        shutil.copy2(prior / 'build-cache/libps2game.a', archive)
    require(binding(archive) == library_receipt['build_cache']['libps2game.a'], 'Staged game archive hash mismatch')
    imported = [arg for arg in args if not arg.startswith('-DPS2_GAME_LIB=')]
    imported.append('-DPS2_GAME_LIB=' + archive.as_posix())
    print(f'Verified {len(library_receipt["game_compile"]["units"])} generated CMake commands and exact archive bytes', flush=True)
    with (run / 'out/resumed-build.log').open('wb') as log:
        subprocess.run(imported, cwd=work, check=True, stdout=log, stderr=subprocess.STDOUT)
        require(not bind_plan(work, *compile_inputs, native_windows=native.as_posix())['units'], 'Imported plan recompiles game code')
        consumer = builder['verify_game_import'](work, archive.as_posix())
        subprocess.run([imported[0], '--build', '.', '--parallel', '8', '--target', 'ps2run'],
                       cwd=work, check=True, stdout=log, stderr=subprocess.STDOUT)
    require(builder['verify_game_import'](work, archive.as_posix()) == consumer, 'Game archive link contract changed')
    commands = json.loads((work / 'compile_commands.json').read_text(encoding='utf-8'))
    launcher = [row for row in commands if Path(row['file']).name == 'port_launcher.cpp']
    require(len(launcher) == 1 and '-DAT1_EMBEDDED_PLAYER' in launcher[0]['command'], 'Launcher missing from embedded build')
    links = [line for line in (work / 'build.ninja').read_text(encoding='utf-8').splitlines()
             if line.startswith('build ps2run.exe:')]
    require(len(links) == 1 and 'port_launcher.cpp.obj' in links[0], 'Launcher missing from link plan')
    check_sources()
    require(binding(archive) == library_receipt['build_cache']['libps2game.a'], 'Linked game archive changed')
    require(digest(compiler) == plan_receipt['compiler_sha256'] and digest(elf) == plan_receipt['elf_sha256'], 'Tool or ELF changed')

    output = run / 'out/continued-player'
    output.mkdir()
    shutil.copy2(work / 'ps2run.exe', output / 'ArTonelico.exe')
    sdl_dll = Path(definitions['SDL2_DIR']).parents[2] / 'bin/SDL2.dll'
    for dll in (sdl_dll, *(compiler.parent / name for name in ('libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll'))):
        shutil.copy2(dll, output / dll.name)
    for name, expected in plan_receipt['cursor_assets'].items():
        require(binding(project / name) == expected, f'Cursor asset drift: {name}')
        (output / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(project / name, output / name)
    if 'font_assets' in plan_receipt:
        builder['font_profile_tools']().install(project, output, plan_receipt['font_assets'])
    provenance = {
        'platform': 'windows-x64', 'runtime_revision': plan_receipt['runtime_revision'],
        'method': 'Direct Windows continuation of matching staged CMake plan and complete game compile binding',
        'planning_receipt': binding(stopped), 'archive_receipt': binding(before),
        'game_archive': binding(archive), 'game_import': consumer,
        'player': binding(output / 'ArTonelico.exe'), 'configure': imported,
    }
    (output / 'build-receipt.json').write_text(json.dumps(provenance, indent=2) + '\n', encoding='utf-8')
    marker.write_text(str(output) + '\n', encoding='utf-8')
    print(output, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('prior', type=Path)
    parser.add_argument('project', type=Path)
    parser.add_argument('marker', type=Path)
    values = parser.parse_args()
    resume(values.run, values.prior, values.project, values.marker)
