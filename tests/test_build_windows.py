import importlib.util
from pathlib import Path
import struct
import hashlib
import json
import subprocess
import shutil
import sys
import os
import pytest

FIXTURE_FLAGS = ['-DPS2_GPU', '-I$GENERATED', '-I$RUNTIME_INCLUDE', '-ffp-contract=off',
                 '-O3', '-DNDEBUG', '-std=gnu++20', '-Wno-unused-label', '-Wno-unused-variable']

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('build_windows', ROOT / 'tools' / 'build_windows.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def elf_with_sections():
    names = b'\0.text\0.init\0.fini\0.vutext\0.shstrtab\0'
    data = bytearray(1024)
    ident = b'\x7fELF\x01\x01\x01' + bytes(9)
    struct.pack_into('<16sHHIIIIIHHHHHH', data, 0, ident, 2, 8, 1, 0x100000, 0, 512,
                     0x20920001, 52, 32, 0, 40, 6, 5)
    data[256:256 + len(names)] = names
    for index, (name, address, offset, size, flags, kind) in enumerate([
        (b'.text', 0x100000, 128, 16, 6, 1),
        (b'.init', 0x200000, 144, 16, 6, 1),
        (b'.fini', 0x200010, 160, 16, 6, 1),
        (b'.vutext', 0x200020, 176, 16, 6, 1),
        (b'.shstrtab', 0, 256, len(names), 0, 3),
    ], 1):
        struct.pack_into('<10I', data, 512 + index * 40, names.index(name), kind, flags,
                         address, offset, size, 0, 0, 4, 0)
    return data


def test_actual_elf_bootstrap_sections_are_seeded_without_vu_isa_confusion(tmp_path):
    path = tmp_path / 'game.elf'
    path.write_bytes(elf_with_sections())
    assert module.bootstrap_entries(path) == {'.init': 0x200000, '.fini': 0x200010}


def test_non_executable_bootstrap_section_is_not_seeded(tmp_path):
    data = elf_with_sections()
    struct.pack_into('<I', data, 512 + 2 * 40 + 8, 2)
    path = tmp_path / 'game.elf'
    path.write_bytes(data)
    assert module.bootstrap_entries(path) == {'.fini': 0x200010}


@pytest.mark.parametrize('change', ['truncated', 'name', 'code_offset'])
def test_invalid_section_tables_are_rejected(tmp_path, change):
    data = elf_with_sections()
    if change == 'truncated':
        data = data[:600]
    elif change == 'name':
        struct.pack_into('<I', data, 512 + 2 * 40, 999)
    else:
        struct.pack_into('<I', data, 512 + 2 * 40 + 16, 999999)
    path = tmp_path / 'game.elf'
    path.write_bytes(data)
    with pytest.raises(ValueError):
        module.bootstrap_entries(path)


@pytest.fixture
def fixture_repo(tmp_path):
    repo = tmp_path / 'runtime'
    repo.mkdir()
    subprocess.run(['git', 'init', '-q', str(repo)], check=True)
    (repo / 'source.cpp').write_text('original\n')
    subprocess.run(['git', '-C', str(repo), 'add', 'source.cpp'], check=True)
    subprocess.run(['git', '-C', str(repo), '-c', 'user.name=Test fixture', '-c', 'user.email=fixture@example.invalid',
                    'commit', '-q', '-m', 'fixture'], check=True)
    return repo


def make_binding(repo, path):
    path.write_text(json.dumps(module.source_tree_binding().capture(repo)))
    return path


def test_dirty_runtime_needs_explicit_exact_source_binding(fixture_repo, tmp_path):
    repo = fixture_repo
    assert module.source_identity(repo, None)['modified_files'] == {}
    (repo / 'source.cpp').write_text('reviewed video changes\n')
    with pytest.raises(ValueError, match='source-binding'):
        module.source_identity(repo, None)
    binding = make_binding(repo, tmp_path / 'binding.json')
    assert set(module.source_identity(repo, binding)['modified_files']) == {'source.cpp'}


@pytest.mark.parametrize('change', ['content', 'extra', 'revert'])
def test_source_binding_refuses_drift(fixture_repo, tmp_path, change):
    repo = fixture_repo
    (repo / 'source.cpp').write_text('reviewed video changes\n')
    binding = make_binding(repo, tmp_path / 'binding.json')
    if change == 'content':
        (repo / 'source.cpp').write_text('unreviewed changes\n')
    elif change == 'extra':
        (repo / 'unrelated.hpp').write_text('not bound\n')
    else:
        (repo / 'source.cpp').write_text('original\n')
    with pytest.raises(ValueError, match='drift'):
        module.source_identity(repo, binding)


@pytest.fixture
def build_inputs(fixture_repo, tmp_path):
    runtime = fixture_repo
    include = runtime / 'runtime/include/ps2'
    include.mkdir(parents=True)
    (include / 'generated.hpp').write_text('#include "cpu.hpp"\n#include <cstdint>\n')
    (include / 'cpu.hpp').write_text('#include "detail/abi.hpp"\nstruct Cpu {};\n')
    (include / 'detail').mkdir()
    (include / 'detail/abi.hpp').write_text('#pragma once\n// original ABI\n')
    (include / 'system.hpp').write_text('// not a dependency of generated code\n')
    subprocess.run(['git', '-C', str(runtime), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Test fixture', '-c', 'user.email=fixture@example.invalid',
                    'commit', '-q', '-m', 'headers'], check=True)
    elf = tmp_path / 'game.elf'
    elf.write_bytes(elf_with_sections())
    old = tmp_path / 'original-generated'
    old.mkdir()
    (old / 'unit.cpp').write_text('#include "units.hpp"\nint game() { return 42; }\n')
    (old / 'registry.cpp').write_text('#include "units.hpp"\n')
    (old / 'units.hpp').write_text('#pragma once\n#include "ps2/generated.hpp"\n')
    new = tmp_path / 'new-generated'
    shutil.copytree(old, new)
    sdk = tmp_path / 'sdk'
    compiler = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
    compiler.parent.mkdir(parents=True)
    compiler.write_bytes(b'synthetic compiler identity')
    compile_binding = {'target': module.WINDOWS_TARGET, 'basis': 'cmake-compile-commands',
                       'units': {name: FIXTURE_FLAGS.copy() for name in ['registry.cpp', 'unit.cpp']}}
    return {'runtime': runtime, 'elf': elf, 'generated': new, 'old': old, 'compiler': compiler,
            'compile': compile_binding, 'sdk': sdk}


def stage_ru_sources(runtime):
    sources = {**module.TEXT_NATIVE_SOURCES, **module.RU_NATIVE_SOURCES}
    cmake = runtime / 'CMakeLists.txt'
    cmake.write_text((cmake.read_text() if cmake.exists() else '') + '\n' +
                     'target_include_directories(ps2runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include" "${AT1_NATIVE_SOURCE_DIR}")\n' +
                     '\n'.join(module._NATIVE_SOURCES.direct_cmake_source(public)
                               for public, staged in sources.items() if public == staged) + '\n')
    for public, staged in sources.items():
        if public == staged:
            continue
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    # A shared owner can require another shared header. Stage the actual
    # include closure (text renderer -> native UI -> source coordinates),
    # without staging unrelated optional modules from the full runtime.
    while support := module.host_support_sources(runtime).items() - sources.items():
        for public, staged in support:
            if public == staged:
                with cmake.open('a') as stream:
                    stream.write(module._NATIVE_SOURCES.direct_cmake_source(public) + '\n')
            else:
                target = runtime / staged
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / public, target)
            sources[public] = staged
    return {public: module.digest(ROOT / public) for public in sources}


def stage_name_sources(runtime):
    cmake = runtime / 'CMakeLists.txt'
    cmake.write_text((cmake.read_text() if cmake.exists() else '') + '\n' +
                     '\n'.join(module._NATIVE_SOURCES.direct_cmake_source(public)
                               for public in module.NAME_NATIVE_SOURCES) + '\n')
    return {public: module.digest(ROOT / public) for public in module.NAME_NATIVE_SOURCES}


def stage_system_sources(runtime):
    # The GPU bridge is a direct dependency even without a text hook receipt.
    consumer = runtime / 'runtime/src/render/gpu/hwdraw.cpp'
    if not consumer.exists():
        consumer.parent.mkdir(parents=True, exist_ok=True)
        consumer.write_text('#include "at1_native_ui_bridge.hpp"\n')
    sources = {**module.SYSTEM_NATIVE_SOURCES,
               **module.host_support_sources(ROOT / 'upstream/runtime')}
    for public, staged in sources.items():
        if public == staged:
            continue
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    cmake = runtime / 'CMakeLists.txt'
    cmake.write_text((cmake.read_text() if cmake.exists() else '') + '\n' +
                     '\n'.join(module._NATIVE_SOURCES.direct_cmake_source(public)
                               for public, staged in sources.items() if public == staged) + '\n')
    return {public: module.digest(ROOT / public) for public in sources}


@pytest.mark.parametrize('directive,message', [
    ('#include "missing.hpp"\n', 'missing quoted header'),
    ('#define HEADER "ps2/generated.hpp"\n#include HEADER\n', 'unbound macro include'),
    ('#include "../../outside.hpp"\n', 'missing quoted header'),
])
def test_unresolved_include_dependencies_fail_closed(build_inputs, directive, message):
    (build_inputs['generated'] / 'extra.hpp').write_text(directive)
    with pytest.raises(ValueError, match=message):
        module.game_inputs(build_inputs['generated'], build_inputs['runtime'])


def test_aot_engine_source_headers_are_bound_transitively(build_inputs):
    generated, runtime = build_inputs['generated'], build_inputs['runtime']
    (generated / 'native_effect.hpp').write_text('#include "effect_author.hpp"\n')
    adapter = runtime / 'runtime/include/effect_author.hpp'
    adapter.write_text('#include "../../engine/include/at1/effect.hpp"\n')
    engine = runtime / 'engine/include/at1'
    engine.mkdir(parents=True)
    (engine / 'effect.hpp').write_text('#include "material.hpp"\n')
    material = engine / 'material.hpp'
    material.write_text('constexpr int blend = 1;\n')
    headers = module.game_inputs(generated, runtime)['runtime_headers']
    names = {'runtime/include/effect_author.hpp', 'engine/include/at1/effect.hpp', 'engine/include/at1/material.hpp'}
    assert names <= headers.keys()
    material.write_text('constexpr int blend = 3;\n')
    changed = module.game_inputs(generated, runtime)['runtime_headers']
    assert {name for name in headers if changed[name] != headers[name]} == {'engine/include/at1/material.hpp'}
    (runtime / 'engine/private.hpp').write_text('constexpr int outside = 0;\n')
    material.write_text('#include "../../private.hpp"\n')
    with pytest.raises(ValueError, match='missing quoted header'):
        module.game_inputs(generated, runtime)


def test_aot_canonical_headers_use_real_include_order(build_inputs, tmp_path):
    generated, runtime = build_inputs['generated'], build_inputs['runtime']
    native = tmp_path / 'native'
    native.mkdir()
    (generated / 'scene.hpp').write_text('#include "at1_scene_lists.hpp"\n')
    (native / 'at1_scene_lists.hpp').write_text('#include "scene_detail.hpp"\n')
    (native / 'scene_detail.hpp').write_text('// canonical sibling\n')
    (runtime / 'runtime/include/scene_detail.hpp').write_text('// different search root\n')
    current = module.game_inputs(generated, runtime, native_root=native)
    headers = current['runtime_headers']
    assert {'native/at1_scene_lists.hpp', 'native/scene_detail.hpp'} <= headers.keys()
    assert 'runtime/include/scene_detail.hpp' not in headers
    write_compile_database(tmp_path, generated, runtime / 'runtime/include', build_inputs['compiler'],
                           flags=[*FIXTURE_FLAGS, '-I' + str(native)])
    plan = module.game_compile_commands(tmp_path, str(generated), str(runtime / 'runtime/include'),
                                        str(build_inputs['compiler']), module.WINDOWS_TARGET,
                                        native_windows=str(native))
    assert all('-I$NATIVE_INCLUDE' in flags for flags in plan['units'].values())


def write_compile_database(build, generated, include, compiler, flags=None):
    entries = []
    for source in sorted(generated.glob('*.cpp')):
        actual_flags = [item.replace('$GENERATED', str(generated)).replace('$RUNTIME_INCLUDE', str(include))
                        for item in (flags or FIXTURE_FLAGS)]
        entries.append({'file': str(source), 'directory': str(build),
                        'command': ' '.join([str(compiler), *actual_flags,
                                             '-o', f'CMakeFiles/ps2game.dir/{source.name}.obj', '-c', str(source)])})
    entries.append({'file': str(ROOT / 'native/port_launcher.cpp'), 'directory': str(build),
                    'command': str(compiler) + ' -DAT1_EMBEDDED_PLAYER -c port_launcher.cpp'})
    (build / 'compile_commands.json').write_text(json.dumps(entries))
    (build / 'CMakeCache.txt').touch()
    edges = ['build ps2run.exe: CXX_EXECUTABLE_LINKER__ps2run_Release main.obj port_launcher.cpp.obj\n']
    (build / 'build.ninja').write_text(''.join(edges))


def test_actual_cmake_compile_commands_bind_per_unit_flags_and_target(build_inputs, tmp_path):
    cache = build_inputs
    write_compile_database(tmp_path, cache['generated'], cache['runtime'] / 'runtime/include', cache['compiler'])
    actual = module.game_compile_commands(tmp_path, str(cache['generated']), str(cache['runtime'] / 'runtime/include'),
                                          str(cache['compiler']), module.WINDOWS_TARGET)
    assert actual == cache['compile']


def stage_complete_native_runtime(runtime):
    original = ROOT / 'upstream/runtime'
    mappings = {**module.native_profile_sources(), **module.DESKTOP_NATIVE_SOURCES,
                **module.RECIPE_DESKTOP_NATIVE_SOURCES}
    for public, staged in mappings.items():
        if public == staged:
            continue
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((ROOT / public).read_bytes())
    for name in (*module.ADX_SOURCES, *module._NATIVE_SOURCES.SCENE_CAMERA_HEADERS, 'CMakeLists.txt', 'host/game_data_boot.hpp',
                 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp', 'runtime/src/kernel.cpp',
                 'runtime/src/iop/sio2.cpp', 'runtime/src/iop/sio2.hpp',
                 'runtime/src/iop/card_filesystem.cpp', 'runtime/src/iop/card_filesystem.hpp',
                 'runtime/include/ps2/recipe_pointer_setter.hpp', 'runtime/include/ps2/items_target_setter.hpp',
                 'runtime/include/ps2/battle_pointer_setter.hpp', 'runtime/include/ps2/native_video.hpp',
                 'runtime/src/at1_encounter_gauge.cpp', 'runtime/include/at1_inventory_quantity.hpp',
                 'runtime/src/render/gpu/hwdraw.wgsl'):
        target = runtime / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((original / name).read_bytes())
    subprocess.run(['git', '-C', str(runtime), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Test fixture', '-c',
                    'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'complete native fixture'], check=True)


def install_fake_windows_boundary(cache, tmp_path, monkeypatch, *, tamper_on_build=None,
                                  real_transforms=False, translation_source=None, build_cache=False):
    """Exercise the full producer/cache/publication graph with explicit boundaries.

    Canonical source, cache and receipt integrity checks are real. The synthetic
    ELF cannot run retail transforms; those are covered by the composition suite.
    real_transforms=True retains that separate, exact-retail integration fixture.
    """
    if not real_transforms:
        stage_complete_native_runtime(cache['runtime'])
        monkeypatch.setattr(module, 'validate_ui_profile_receipt', lambda *a, **k: {})
        monkeypatch.setattr(module, 'validate_slice_receipts', lambda *a, **k: {})
        monkeypatch.setattr(module, 'validate_texture_label_receipt', lambda *a, **k: {})
    sdk = cache['sdk']
    cmd = sdk / 'cmd.exe'
    cmd.write_bytes(b'synthetic Windows command interpreter')
    monkeypatch.setenv('AT1_WINDOWS_CMD', str(cmd))
    for name in ['cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe', 'ninja-windows/ninja.exe',
                 'ps2-native-deps/windows-x64/sdl2/bin/SDL2.dll']:
        path = sdk / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b'shared synthetic dependency')
    translator = tmp_path / 'eerecomp'
    translator.write_bytes(b'synthetic translator')
    (cache['compiler'].parent / 'llvm-ar.exe').write_bytes(b'synthetic archiver')
    for name in ('libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll'):
        (cache['compiler'].parent / name).write_bytes(b'synthetic bundled runtime')
    obj, out = tmp_path / 'obj', tmp_path / 'out'
    obj.mkdir()
    out.mkdir()
    for key, path in [('AGENT_OBJ_DIR', obj), ('AGENT_OUT_DIR', out), ('AGENT_RUN_DIR', tmp_path)]:
        monkeypatch.setenv(key, str(path))
    monkeypatch.setattr(module, 'winpath', lambda path: str(path.resolve()))
    real_run, real_output = subprocess.run, subprocess.check_output
    events = []
    build = obj / 'w'
    new = tmp_path / 'produced-generated'
    destination = tmp_path / 'produced-build'

    def output(command, **kwargs):
        if command == [str(cache['compiler']), '-dumpmachine']:
            return module.WINDOWS_TARGET + '\n'
        return real_output(command, **kwargs)

    def run(command, **kwargs):
        if Path(command[0]).name == 'cargo' and command[1] in ('build', 'rustc'):
            directory = Path(command[command.index('--target-dir') + 1])
            target = command[command.index('--target') + 1]
            library = directory / target / 'release/libat1_vulkan_hal.a'
            library.parent.mkdir(parents=True, exist_ok=True)
            library.write_bytes(b'synthetic direct HAL compiler boundary')
            return subprocess.CompletedProcess(command, 0)
        if command[0] == str(translator):
            events.append('translate')
            translated = Path(command[command.index('--out') + 1])
            for source in (translation_source or cache['old']).iterdir():
                shutil.copy2(source, translated / source.name)
        elif len(command) > 2 and Path(command[1]).name in [
                'instrument_text_units.py', 'instrument_widescreen_units.py', 'instrument_fmv_units.py',
                'instrument_ui_text_units.py', 'instrument_name_text_units.py',
                'instrument_resource_units.py', 'instrument_audio_units.py', 'instrument_authored_effect_units.py',
                'instrument_texture_label_units.py']:
            mode = Path(command[1]).stem.removeprefix('instrument_').removesuffix('_units')
            events.append(mode + '-' + command[2])
            if real_transforms:
                return real_run(command, **kwargs)
            binding = Path(command[command.index('--binding') + 1])
            if command[2] == 'snapshot':
                binding.write_text('{"fixture_binding":true}')
            else:
                source = Path(command[command.index('--input') + 1])
                target = Path(command[command.index('--output') + 1])
                shutil.copytree(source, target)
                result_name = dict(module.NATIVE_TRANSFORMS)[mode]
                result = {'fixture_receipt': True}
                if mode in ('ui_text', 'name_text', 'texture_label'):
                    owners = (('at1_ui_text','at1_input_prompts','at1_system_menu') if mode == 'ui_text'
                              else ('at1_texture_labels',) if mode == 'texture_label' else ('at1_name_text',))
                    result['module_sources'] = {'native/'+owner+ext: module.digest(ROOT/('native/'+owner+ext))
                                                for owner in owners for ext in ('.hpp','.cpp')}
                    if mode == 'ui_text':
                        # Model the declared generated-list owners; the GPU
                        # bridge belongs to the renderer's separate source set.
                        for public in (*module.SYSTEM_NATIVE_SOURCES,
                                       'native/at1_text_layout.hpp', 'native/at1_help_layout.hpp'):
                            if public == 'native/at1_native_ui_bridge.hpp':
                                continue
                            result['module_sources'][public] = module.digest(ROOT / public)
                        result['source_profile'] = module.ui_source_profile(ROOT)
                        result['input'] = {'profile_id': result['source_profile']['id'],
                                           'profile_sha256': result['source_profile']['sha256']}
                if mode == 'texture_label':
                    result['module_sources'] = {name: module.digest(ROOT / name) for name in
                        (*module.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp')}
                (target / result_name).write_text(json.dumps(result))
        elif command[0].endswith('/cmd.exe'):
            shell = command[-1]
            # Model the actual mapped cwd, including disposable preflight trees,
            # and execute both stages when configure/build share one CMD.
            cwd = Path(shell.removeprefix('pushd ').split(' && (', 1)[0].replace('\\', '/'))
            if ' -S ' in shell:
                events.append('configure-full')
                configured_runtime = Path(shell.split(' -S ', 1)[1].split(' ', 1)[0])
                configured_generated = Path(shell.split('-DPS2_GENERATED=', 1)[1].split(' ', 1)[0])
                write_compile_database(cwd, configured_generated, configured_runtime / 'runtime/include', cache['compiler'])
            if ' -E copy compile_commands.json build.ninja ' in shell:
                capture = Path(shell.split(' -E copy compile_commands.json build.ninja ', 1)[1].split(' && ', 1)[0])
                assert capture != cwd and ' -S ' in shell and '--build' in shell
                assert shell.index(' -S ') < shell.index(' -E copy ') < shell.index('--build')
                for name in ('compile_commands.json', 'build.ninja'):
                    shutil.copy2(cwd / name, capture / name)
            if '--build' in shell:
                events.append('build')
                (cwd / 'ps2run.exe').write_bytes(b'new runtime executable')
                if tamper_on_build:
                    tamper_on_build(cwd, new)
        else:
            return real_run(command, **kwargs)
        return subprocess.CompletedProcess(command, 0)

    if not real_transforms:
        def api(script, source, target, elf, **options):
            mode = script.stem.removeprefix('instrument_').removesuffix('_units')
            events.append(mode + '-api')
            shutil.copytree(source, target)
            result: dict = {'fixture_receipt': True}
            if mode in ('pointer', 'recipe_pointer', 'menu_keyboard'):
                mappings = module.RECIPE_DESKTOP_NATIVE_SOURCES if mode == 'recipe_pointer' else module.DESKTOP_NATIVE_SOURCES
                result.update(adapter_sources={name: module.digest(ROOT / name) for name in mappings}, desktop_modal=True)
                if mode == 'recipe_pointer': result['format'] = 'at1-recipe-pointer-output-v1'
            if mode == 'battle_pointer':
                result['module'] = {Path(name).name: module.digest(ROOT / name) for name in module.BATTLE_NATIVE_SOURCES}
            if mode == 'save_backgrounds':
                name = 'native/at1_save_phase_art.hpp'
                result['module_sources'] = {name: module.digest(ROOT / name)}
            if mode in ('controller', 'card'):
                runtime = options['runtime']
                assert runtime == cache['runtime']
                owner = 'at1_native_controller' if mode == 'controller' else 'at1_card_service'
                adapters = ('sio2.cpp', 'sio2.hpp')
                if mode == 'card':
                    adapters += ('card_filesystem.cpp', 'card_filesystem.hpp')
                result['module_sources'] = {
                    'native/' + name: module.digest(ROOT / 'native' / name)
                    for name in (owner + '.cpp', owner + '.hpp')
                }
                result['module_sources'].update({
                    'upstream/runtime/runtime/src/iop/' + name:
                    module.digest(runtime / 'runtime/src/iop' / name)
                    for name in adapters
                })
            if mode == 'movie_file':
                runtime = options['runtime']
                assert runtime == cache['runtime']
                result['module_sources'] = {name: module.digest(ROOT / name) for name in
                                            ('native/at1_movie_file.cpp', 'native/at1_movie_file.hpp')}
                result['module_sources'].update({
                    'upstream/runtime/' + name: module.digest(runtime / name)
                    for name in ('runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp')
                })
            if mode in ('controller', 'card', 'movie_file', 'battle_pointer', 'menu_keyboard', 'save_backgrounds', 'screen'):
                (target / dict(module.NATIVE_TRANSFORMS)[mode]).write_text(json.dumps(result))
            return result
        monkeypatch.setattr(module, 'apply_api_transform', api)

    monkeypatch.setattr(module.subprocess, 'check_output', output)
    monkeypatch.setattr(module.subprocess, 'run', run)
    argv = ['build_windows.py', '--runtime', str(cache['runtime']), '--translator', str(translator),
            '--elf', str(cache['elf']), '--generated', str(new), '--destination', str(destination),
            '--sdk-root', str(sdk)]
    if not build_cache:
        argv.append('--no-build-cache')
    monkeypatch.setattr(sys, 'argv', argv)
    return argv, events, destination, out


def advance_fake_windows_run(argv, root, monkeypatch):
    """New agent-storage directories with the same toolchain and persistent cache."""
    root.mkdir()
    for key, name in [('AGENT_OBJ_DIR', 'obj'), ('AGENT_OUT_DIR', 'out'), ('AGENT_RUN_DIR', 'run')]:
        path = root / name
        path.mkdir()
        monkeypatch.setenv(key, str(path))
    for option, name in [('--generated', 'generated'), ('--destination', 'published')]:
        argv[argv.index(option) + 1] = str(root / name)
    return root / 'published'


@pytest.mark.parametrize('custom_cache', [False, True])
def test_persistent_workspace_survives_agent_cleanup_and_retains_objects(build_inputs, tmp_path, monkeypatch, custom_cache):
    argv, events, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch, build_cache=True)
    argv += ['--jobs', '5']
    cache_root = tmp_path / 'durable-cache' if custom_cache else build_inputs['sdk'] / 'at1-build-cache'
    if custom_cache:
        argv += ['--cache-dir', str(cache_root)]
    assert module.main() == 0
    first = json.loads((destination / 'build-receipt.json').read_text())
    workspace = Path(first['build_workspace']['path'])
    assert workspace.parent == cache_root
    assert first['build_workspace']['mode'] == 'incremental'
    assert first['build_workspace']['reused'] is False
    assert first['jobs'] == 5
    assert all(value >= 0 for value in first['timings'].values())
    assert '-DPS2_GENERATED=' + str(workspace / 'generated') in first['mapped_configure']
    assert '-DPS2_EMBEDDED_PLAYER_SOURCE=' + str(workspace / 'source/native/port_launcher.cpp') in first['mapped_configure']
    assert not (workspace / 'source/upstream/runtime/.git').exists()
    generated = workspace / 'generated/unit.cpp'
    old_mtime = generated.stat().st_mtime_ns
    objects = workspace / 'build/CMakeFiles/ps2game.dir/unit.cpp.obj'
    objects.parent.mkdir(parents=True)
    objects.write_bytes(b'compiled object retained across agent runs')
    ninja_log = workspace / 'build/.ninja_log'
    ninja_log.write_bytes(b'prior Ninja build history')
    # The old producer paths disappear exactly as they do after agent cleanup.
    shutil.rmtree(tmp_path / 'obj')
    shutil.rmtree(tmp_path / 'out')
    shutil.rmtree(Path(first['generated']))
    second_destination = advance_fake_windows_run(argv, tmp_path / 'second', monkeypatch)
    assert module.main() == 0
    second = json.loads((second_destination / 'build-receipt.json').read_text())
    assert second['build_workspace']['path'] == str(workspace)
    assert second['build_workspace']['reused'] is True
    assert first['translation_cache']['mode'] == 'miss'
    assert second['translation_cache']['mode'] == 'hit'
    assert events.count('translate') == 1
    assert generated.stat().st_mtime_ns == old_mtime
    assert objects.read_bytes() == b'compiled object retained across agent runs'
    assert ninja_log.read_bytes() == b'prior Ninja build history'


@pytest.mark.parametrize('change', ['runtime', 'generated', 'removed_generated', 'compiler'])
def test_persistent_workspace_stages_current_inputs_and_separates_compilers(build_inputs, tmp_path, monkeypatch, change):
    argv, _, destination, _ = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch, build_cache=True)
    assert module.main() == 0
    first = json.loads((destination / 'build-receipt.json').read_text())
    first_workspace = Path(first['build_workspace']['path'])
    old_generated_mtime = (first_workspace / 'generated/unit.cpp').stat().st_mtime_ns
    if change == 'runtime':
        changed = build_inputs['runtime'] / 'source.cpp'
        changed.write_text('updated runtime implementation\n')
        subprocess.run(['git', '-C', str(build_inputs['runtime']), 'add', 'source.cpp'], check=True)
        subprocess.run(['git', '-C', str(build_inputs['runtime']), '-c', 'user.name=Test fixture',
                        '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'runtime edit'], check=True)
    elif change == 'generated':
        (build_inputs['old'] / 'unit.cpp').write_text('#include "units.hpp"\nint game() { return 43; }\n')
    elif change == 'removed_generated':
        (build_inputs['old'] / 'registry.cpp').unlink()
    else:
        build_inputs['compiler'].write_bytes(b'new compiler version at the same path')
    if change in ('generated', 'removed_generated'):
        # The real translator cannot emit different bytes for the same inputs.
        Path(argv[argv.index('--translator') + 1]).write_bytes(b'changed translator identity')
    next_destination = advance_fake_windows_run(argv, tmp_path / 'next', monkeypatch)
    assert module.main() == 0
    current = json.loads((next_destination / 'build-receipt.json').read_text())
    workspace = Path(current['build_workspace']['path'])
    if change == 'compiler':
        assert workspace != first_workspace
        assert current['build_workspace']['reused'] is False
    else:
        assert workspace == first_workspace
        if change == 'runtime':
            assert (workspace / 'source/upstream/runtime/source.cpp').read_text() == 'updated runtime implementation\n'
            assert (workspace / 'generated/unit.cpp').stat().st_mtime_ns == old_generated_mtime
        elif change == 'generated':
            assert 'return 43' in (workspace / 'generated/unit.cpp').read_text()
        else:
            assert not (workspace / 'generated/registry.cpp').exists()
            assert 'registry.cpp' not in current['game_compile']['units']


@pytest.mark.parametrize('mode', ['fastboot', 'menu_keyboard'])
def test_mandatory_api_refusal_prevents_compilation_and_publication(build_inputs, tmp_path, monkeypatch, mode):
    _, events, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    apply = module.apply_api_transform
    def refuse(script, *args, **kwargs):
        if script.name == 'instrument_' + mode + '_units.py':
            raise ValueError('controlled mandatory transform refusal')
        return apply(script, *args, **kwargs)
    monkeypatch.setattr(module, 'apply_api_transform', refuse)
    with pytest.raises(ValueError, match='mandatory transform refusal'):
        module.main()
    assert 'build' not in events and not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('tamper', ['compiler', 'generated'])
def test_main_refuses_changed_inputs_during_execution(build_inputs, tmp_path, monkeypatch, tamper):
    def change(build, generated):
        path = build_inputs['compiler'] if tamper == 'compiler' else generated / 'unit.cpp'
        path.write_bytes(path.read_bytes() + b'// racing edit\n')
    argv, events, destination, out = install_fake_windows_boundary(
        build_inputs, tmp_path, monkeypatch, tamper_on_build=change)
    with pytest.raises(RuntimeError, match='changed during native compilation'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


def test_normal_build_rejects_compile_plan_changed_after_configure(build_inputs, tmp_path, monkeypatch):
    def regenerate(build, generated):
        database = build / 'compile_commands.json'
        entries = json.loads(database.read_text())
        next(entry for entry in entries if entry['file'] == str(generated / 'unit.cpp'))['command'] += ' -DFLAG_DRIFT'
        database.write_text(json.dumps(entries))

    _, events, destination, out = install_fake_windows_boundary(
        build_inputs, tmp_path, monkeypatch, tamper_on_build=regenerate)
    with pytest.raises(RuntimeError, match='generated game compile contract changed'):
        module.main()
    assert events.count('configure-full') == 1
    assert not destination.exists()
    receipt = json.loads((out / 'build-receipt.json').read_text())
    assert receipt['game_compile'] == build_inputs['compile']
    assert receipt['status'] == 'failed'


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source'])
def test_widescreen_receipt_or_source_drift_prevents_publication(build_inputs, tmp_path, monkeypatch, artifact):
    def tamper(build, generated):
        path = {'binding': generated / 'widescreen-hooks-binding.json',
                'receipt': generated / 'at1-widescreen-instrumentation.json',
                'raw_source': tmp_path / 'obj/fastboot-generated/unit.cpp'}[artifact]
        path.write_bytes(path.read_bytes() + b'\n')
    argv, _, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch, tamper_on_build=tamper)
    with pytest.raises(RuntimeError, match='widescreen transform inputs changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source', 'direct_header', 'direct_system', 'direct_ui_source', 'direct_prompt_source'])
def test_ui_bound_artifact_drift_never_publishes(build_inputs, tmp_path, monkeypatch, artifact):
    cache = build_inputs
    stage_ru_sources(cache['runtime'])
    stage_system_sources(cache['runtime'])
    def tamper(build, generated):
        path = {'binding': generated/'ui_text-hooks-binding.json',
                'receipt': generated/'at1-ui-instrumentation.json',
                'raw_source': tmp_path/'obj/battle_pointer-generated/unit.cpp',
                'direct_header': build.parent/'source/native/at1_ui_text.hpp',
                'direct_ui_source': build.parent/'source/native/at1_ui_text.cpp',
                'direct_prompt_source': build.parent/'source/native/at1_input_prompts.cpp',
                'direct_system': build.parent/'source/native/at1_system_menu.cpp'}[artifact]
        path.write_bytes(path.read_bytes()+b'\n')
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch,
        tamper_on_build=tamper, build_cache=artifact.startswith('direct_'))
    with pytest.raises((RuntimeError, ValueError), match='ui_text transform inputs changed|runtime source is modified|compiled native source changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out/'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('mode,source,change', [
    ('ui_text', 'native/at1_ui_text.cpp', 'hash'),
    ('ui_text', 'native/at1_system_menu.cpp', 'hash'),
    ('ui_text', 'native/at1_native_ui.hpp', 'hash'),
    ('ui_text', 'native/at1_native_ui.hpp', 'missing'),
    ('ui_text', 'native/at1_help_layout.hpp', 'missing'),
    ('ui_text', 'native/at1_ui_coordinates.hpp', 'missing'),
    ('ui_text', 'native/at1_ui_coordinates.hpp', 'hash'),
    ('ui_text', 'native/at1_native_ui_bridge.hpp', 'unknown'),
    ('ui_text', 'native/unrelated.hpp', 'unknown'),
    ('name_text', 'native/at1_name_text.cpp', 'hash'),
])
def test_ui_instrumenter_module_source_claim_must_match_staged_canonical_sources(build_inputs, tmp_path, monkeypatch, mode, source, change):
    cache = build_inputs
    stage_ru_sources(cache['runtime'])
    stage_system_sources(cache['runtime'])
    if mode == 'name_text':
        stage_name_sources(cache['runtime'])
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch)
    boundary = module.subprocess.run
    def drift(command, **kwargs):
        result = boundary(command, **kwargs)
        if len(command) > 2 and command[1].endswith('/instrument_'+mode+'_units.py') and command[2] == 'apply':
            path = Path(command[command.index('--output')+1])/('at1-ui-instrumentation.json' if mode=='ui_text' else 'at1-name-instrumentation.json')
            receipt = json.loads(path.read_text())
            if change == 'missing':
                receipt['module_sources'].pop(source)
            else:
                receipt['module_sources'][source] = module.digest(ROOT/source) if change == 'unknown' and (ROOT/source).is_file() else '0'*64
            path.write_text(json.dumps(receipt))
        return result
    monkeypatch.setattr(module.subprocess, 'run', drift)
    with pytest.raises(ValueError, match=('UI' if mode=='ui_text' else 'Name')+' module source binding drift') as error:
        module.main()
    assert source in str(error.value)
    assert 'build' not in events and not destination.exists()
    assert json.loads((out/'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('drift', ['wrong_guard', 'unrelated_byte'])
def test_pointer_refuses_unverified_upstream_edits(raw_aot, monkeypatch, drift):
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    import instrument_pointer_units as pointer
    files = {name: (raw_aot/name).read_bytes() for name in pointer.UNIT_SHA256}
    name = 'unit_0022.cpp'
    anchor = b'L_0018BDD0:\n'
    guard = b'    if (ps2::at1_text::observe(c, 0x0018BDD0u)) return;\n'
    files[name] = b'#include "at1_text_overlay.hpp"\n'+files[name].replace(anchor, anchor+guard, 1)
    assert '0018BDD0' in pointer.sites(files)
    if drift == 'wrong_guard':
        files[name] = files[name].replace(guard, guard.replace(b'0018BDD0', b'0018BDD4'), 1)
    else:
        files[name] += b'// unreviewed whole-unit change\n'
    with pytest.raises(ValueError, match='first instruction drift|unit SHA-256 drift'):
        pointer.sites(files)


@pytest.mark.parametrize('failure', [False, True])
def test_native_build_owns_shared_sdk_lock_and_releases_on_exit(build_inputs, tmp_path, monkeypatch, failure):
    import fcntl
    install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    output = module.subprocess.check_output
    lock_path = build_inputs['sdk'] / '.at1-windows-build.lock'
    observed = []
    def while_native(command, **kwargs):
        if command == [str(build_inputs['compiler']), '-dumpmachine']:
            with lock_path.open('a+b') as other:
                with pytest.raises(BlockingIOError):
                    fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)
            observed.append(True)
            if failure:
                raise RuntimeError('controlled native lock exit')
        return output(command, **kwargs)
    monkeypatch.setattr(module.subprocess, 'check_output', while_native)
    if failure:
        with pytest.raises(RuntimeError, match='controlled native lock exit'):
            module.main()
    else:
        assert module.main() == 0
    assert observed == [True]
    with lock_path.open('a+b') as other:
        fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)


@pytest.mark.parametrize('published_while_waiting', [True, False])
def test_build_race_preserves_the_other_build_receipt(build_inputs, tmp_path, monkeypatch, published_while_waiting):
    import fcntl

    _, _, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    winner_receipt = b'{"status":"built"}\n'
    check_output = module.subprocess.check_output
    flock = fcntl.flock

    def publish_winner():
        destination.mkdir()
        (destination / 'build-receipt.json').write_bytes(winner_receipt)

    def lock_acquired(*args):
        flock(*args)
        if published_while_waiting:
            publish_winner()

    def compiler_target(command, *args, **kwargs):
        if command == [str(build_inputs['compiler']), '-dumpmachine']:
            assert not published_while_waiting, 'build continued after the output was claimed'
            publish_winner()
            raise FileExistsError('fixture build lost the output directory race')
        return check_output(command, *args, **kwargs)

    monkeypatch.setattr(fcntl, 'flock', lock_acquired)
    monkeypatch.setattr(module.subprocess, 'check_output', compiler_target)

    with pytest.raises(FileExistsError):
        module.main()

    assert (destination / 'build-receipt.json').read_bytes() == winner_receipt
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


def test_only_current_caption_source_bindings_are_accepted():
    current = {'format': 'at1-texture-label-unit-output-v3',
               'source_bindings': {'caption_draw': 'unit_0005.cpp', 'startup': 'unit_0006.cpp'}}
    assert module.valid_texture_label_hooks(current)
    for key in current['source_bindings']:
        missing = dict(current['source_bindings']); del missing[key]
        assert not module.valid_texture_label_hooks({**current, 'source_bindings': missing})
        wrong_unit = {**current['source_bindings'], key: 'unit_FFFF.cpp'}
        assert not module.valid_texture_label_hooks({**current, 'source_bindings': wrong_unit})
    assert not module.valid_texture_label_hooks({**current,
        'source_bindings': {**current['source_bindings'], 'flush': 'unit_0001.cpp'}})
    assert not module.valid_texture_label_hooks({**current, 'hooks': {'001069D0': 'unit_0001.cpp'}})
    for fmt in ('at1-texture-label-unit-output-v1', 'at1-texture-label-unit-output-v2', 'unknown'):
        assert not module.valid_texture_label_hooks({**current, 'format': fmt})


@pytest.mark.parametrize('environment_defaults', [False, True])
def test_build_toolchain_can_be_selected_without_private_workspace(build_inputs, tmp_path, monkeypatch, environment_defaults):
    argv, events, destination, _ = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    sdk = build_inputs['sdk']
    if environment_defaults:
        monkeypatch.setenv('AT1_SDK_ROOT', str(sdk))
        at = argv.index('--sdk-root')
        del argv[at:at + 2]
    else:
        monkeypatch.setenv('AT1_SDK_ROOT', str(tmp_path / 'unused-sdk'))
        argv += ['--cmd', str(sdk / 'cmd.exe')]
        monkeypatch.setenv('AT1_WINDOWS_CMD', str(tmp_path / 'unused-cmd.exe'))
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    assert receipt['compiler'] == str(build_inputs['compiler'])
    assert 'build' in events
    assert any(command[0] == str(sdk / 'cmd.exe') for command in receipt['commands'])


@pytest.mark.parametrize('missing', ['sdk', 'cmd', 'AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR'])
def test_missing_build_prerequisite_is_reported_before_publication(build_inputs, tmp_path, monkeypatch, capsys, missing):
    argv, events, destination, _ = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    if missing == 'sdk':
        at = argv.index('--sdk-root')
        del argv[at:at + 2]
        monkeypatch.delenv('AT1_SDK_ROOT', raising=False)
        expected = '--sdk-root or AT1_SDK_ROOT'
    elif missing == 'cmd':
        monkeypatch.delenv('AT1_WINDOWS_CMD', raising=False)
        monkeypatch.setattr(module.shutil, 'which', lambda _: None)
        expected = '--cmd or AT1_WINDOWS_CMD'
    else:
        monkeypatch.delenv(missing)
        expected = missing + ' must name an existing isolated working directory'
    with pytest.raises(SystemExit) as failure:
        module.main()
    assert failure.value.code == 2
    assert expected in capsys.readouterr().err
    assert not destination.exists()
    assert not events


def test_failed_payload_copy_does_not_publish_partial_player(build_inputs, tmp_path, monkeypatch):
    _, events, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    copy = shutil.copy2

    def disk_full(src, dst, *args, **kwargs):
        if Path(src).name == 'libps2runtime.a':
            raise OSError('fixture output volume full')
        return copy(src, dst, *args, **kwargs)

    monkeypatch.setattr(shutil, 'copy2', disk_full)
    with pytest.raises(OSError, match='output volume full'):
        module.main()
    assert 'build' in events
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'
    assert not destination.exists()


def test_missing_player_dll_fails_before_compilation(build_inputs, tmp_path, monkeypatch, capsys):
    _, events, destination, _ = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    (build_inputs['compiler'].parent / 'libunwind.dll').unlink()
    with pytest.raises(SystemExit) as error:
        module.main()
    assert error.value.code == 2 and 'libunwind.dll' in capsys.readouterr().err
    assert not events and not destination.exists()


def test_publication_refuses_late_empty_destination(build_inputs, tmp_path, monkeypatch):
    _, _, destination, out = install_fake_windows_boundary(build_inputs, tmp_path, monkeypatch)
    copy = shutil.copy2

    def claim_destination(src, dst, *args, **kwargs):
        if Path(src).name == 'libps2runtime.a':
            # Link has finished, but even the EXE must not be public yet.
            destination.mkdir()
        return copy(src, dst, *args, **kwargs)

    monkeypatch.setattr(shutil, 'copy2', claim_destination)
    with pytest.raises(FileExistsError):
        module.main()
    assert list(destination.iterdir()) == []
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'
