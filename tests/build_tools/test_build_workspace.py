"""Exercise persistent builds with actual compiler dependencies, without retail data."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

import pytest


ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('build_workspace', ROOT / 'tools/build_workspace.py')
workspace = importlib.util.module_from_spec(spec)
spec.loader.exec_module(workspace)


def test_content_sync_ignores_input_timestamps_and_removes_deleted_sources(tmp_path):
    source, cached = tmp_path / 'source', tmp_path / 'cached'
    source.mkdir()
    (source / 'unit.cpp').write_text('first')
    (source / 'removed.cpp').write_text('gone')
    assert workspace.sync_tree(source, cached)['copied'] == 2
    stamp = (cached / 'unit.cpp').stat().st_mtime_ns
    os.utime(source / 'unit.cpp', ns=(1, 1))
    assert workspace.sync_tree(source, cached)['unchanged'] == 2
    assert (cached / 'unit.cpp').stat().st_mtime_ns == stamp
    (source / 'unit.cpp').write_text('other')  # equal size, deliberately old mtime
    os.utime(source / 'unit.cpp', ns=(1, 1))
    (source / 'removed.cpp').unlink()
    assert workspace.sync_tree(source, cached) == {'copied': 1, 'unchanged': 0, 'removed': 1}
    assert (cached / 'unit.cpp').read_text() == 'other'
    assert (cached / 'unit.cpp').stat().st_mtime_ns > stamp
    assert not (cached / 'removed.cpp').exists()


def test_inventory_excludes_unapproved_inputs_and_overlap(tmp_path):
    source, cached = tmp_path / 'source', tmp_path / 'cached'
    source.mkdir()
    (source / 'runtime.cpp').write_text('current')
    (source / 'ignored.obj').write_text('not source')
    workspace.sync_tree(source, cached, names=['runtime.cpp'])
    assert sorted(p.name for p in cached.iterdir()) == ['runtime.cpp']
    with pytest.raises(ValueError, match='overlap'):
        workspace.sync_tree(source, source / 'cache')
    with pytest.raises(ValueError, match='relative'):
        workspace.sync_tree(source, cached, names=['../escape.cpp'])


def test_auto_jobs_use_cpu_and_memory_limits_with_explicit_override(monkeypatch):
    monkeypatch.delenv('CMAKE_BUILD_PARALLEL_LEVEL', raising=False)
    monkeypatch.setattr(workspace, '_available_cpus', lambda: 16)
    monkeypatch.setattr(workspace, '_available_memory', lambda: 32 * 1024**3)
    assert workspace.default_jobs() == 16
    monkeypatch.setattr(workspace, '_available_memory', lambda: 3 * 1024**3)
    assert workspace.default_jobs() == 2
    assert workspace.default_jobs(8) == 8
    monkeypatch.setenv('CMAKE_BUILD_PARALLEL_LEVEL', '5')
    assert workspace.default_jobs() == 5
    for value in (0, -1, 'invalid'):
        with pytest.raises(ValueError, match='positive integer'):
            workspace.default_jobs(value)


def test_workspace_survives_failure_and_separates_toolchains(tmp_path):
    identity = {'compiler': 'clang-v1', 'flags': '-O3'}
    with pytest.raises(RuntimeError, match='failed build'):
        with workspace.Workspace(tmp_path, identity) as first:
            (first.build / 'build.ninja').write_text('existing plan')
            raise RuntimeError('failed build')
    with workspace.Workspace(tmp_path, identity) as second:
        assert second.reused
        assert second.root == first.root
        assert second.wait_seconds >= 0
    with workspace.Workspace(tmp_path, {**identity, 'compiler': 'clang-v2'}) as third:
        assert not third.reused
        assert third.root != first.root


def test_real_ninja_rebuilds_only_changed_dependencies_after_agent_cleanup(tmp_path):
    cmake, ninja = shutil.which('cmake'), shutil.which('ninja')
    compiler = shutil.which('clang++') or shutil.which('g++')
    if not all((cmake, ninja, compiler)):
        pytest.skip('CMake, Ninja and a C++ compiler are required for the real incremental build')
    runtime = tmp_path / 'run-one/runtime'
    generated = tmp_path / 'run-one/generated'
    runtime.mkdir(parents=True)
    generated.mkdir()
    files = {
        'CMakeLists.txt': '''cmake_minimum_required(VERSION 3.20)
project(incremental_fixture CXX)
file(GLOB units CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
add_library(game STATIC ${units})
target_include_directories(game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/embedded_shader.cpp"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/shader.cpp.in" "${CMAKE_BINARY_DIR}/embedded_shader.cpp"
    DEPENDS shader.cpp.in)
add_library(runtime STATIC runtime.cpp "${CMAKE_BINARY_DIR}/embedded_shader.cpp")
add_executable(player main.cpp)
target_link_libraries(player PRIVATE game runtime)
''',
        'shared.hpp': '#define VALUE 3\n',
        'runtime.cpp': 'int native_value() { return 7; }\n',
        'shader.cpp.in': 'int shader_value() { return 11; }\n',
        'main.cpp': '#include <cstdio>\nint game_value(); int native_value(); int shader_value();\n'
                    'int main() { std::printf("%d\\n", game_value()+native_value()+shader_value()); }\n',
    }
    for name, content in files.items():
        (runtime / name).write_text(content)
    (generated / 'unit_a.cpp').write_text('#include "shared.hpp"\nint game_value() { return VALUE; }\n')
    (generated / 'unit_b.cpp').write_text('#include "shared.hpp"\nint unused_value() { return VALUE; }\n')
    (generated / 'receipt.json').write_text('{"run": 1}')
    identity = {'compiler': compiler, 'configuration': 'fixture-release'}
    timings = {}

    def build(label):
        started = time.perf_counter()
        with workspace.Workspace(tmp_path / 'persistent', identity) as ws:
            workspace.sync_tree(runtime, ws.source)
            workspace.sync_tree(generated, ws.generated)
            # WSL drops this file because its pushd drive can change. Retaining
            # CMakeFiles and Ninja dependency logs must still preserve objects.
            (ws.build / 'CMakeCache.txt').unlink(missing_ok=True)
            subprocess.run([cmake, '-S', str(ws.source), '-B', str(ws.build), '-G', 'Ninja',
                            '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_CXX_COMPILER=' + compiler,
                            '-DCMAKE_MAKE_PROGRAM=' + ninja, '-DPS2_GENERATED=' + str(ws.generated)],
                           check=True, capture_output=True, text=True)
            result = subprocess.run([cmake, '--build', str(ws.build), '--parallel', '2'],
                                    check=True, capture_output=True, text=True)
            objects = {p.name: p.stat().st_mtime_ns for p in ws.build.rglob('*')
                       if p.suffix in ('.o', '.obj') and 'CMakeFiles' in p.parts and 'CMakeScratch' not in p.parts
                       and not p.name.startswith('CMakeCXXCompilerId')}
            output = subprocess.check_output([str(ws.build / ('player.exe' if os.name == 'nt' else 'player'))], text=True).strip()
            timings[label] = round(time.perf_counter() - started, 4)
            return ws, objects, result.stdout, output

    def changed(before, after):
        return {name.split('.cpp.')[0] for name in after if before.get(name) != after[name]}

    ws, cold, _, output = build('cold')
    assert output == '21'
    assert {'unit_a', 'unit_b', 'runtime', 'main', 'embedded_shader'} <= {n.split('.cpp.')[0] for n in cold}
    # Simulate an agent's temporary directories disappearing completely.
    shutil.copytree(runtime.parent, tmp_path / 'run-two')
    shutil.rmtree(runtime.parent)
    runtime, generated = tmp_path / 'run-two/runtime', tmp_path / 'run-two/generated'
    (generated / 'receipt.json').write_text('{"run": 2}')
    _, warm, log, output = build('unchanged_after_cleanup')
    assert changed(cold, warm) == set()
    assert 'no work to do' in log
    assert output == '21'

    (runtime / 'runtime.cpp').write_text('int native_value() { return 17; }\n')
    os.utime(runtime / 'runtime.cpp', ns=(1, 1))
    _, native, _, output = build('one_runtime_source')
    assert changed(warm, native) == {'runtime'}
    assert output == '31'

    (runtime / 'shader.cpp.in').write_text('int shader_value() { return 21; }\n')
    _, shader, _, output = build('one_shader')
    assert changed(native, shader) == {'embedded_shader'}
    assert output == '41'

    (generated / 'unit_a.cpp').write_text('#include "shared.hpp"\nint game_value() { return VALUE+1; }\n')
    _, game, _, output = build('one_game_unit')
    assert changed(shader, game) == {'unit_a'}
    assert output == '42'

    (runtime / 'shared.hpp').write_text('#define VALUE 13\n')
    _, header, _, output = build('shared_header')
    assert changed(game, header) == {'unit_a', 'unit_b'}
    assert output == '52'

    (generated / 'unit_b.cpp').unlink()
    _, removed, _, output = build('removed_game_unit')
    assert changed(header, removed) == set()
    assert not (ws.generated / 'unit_b.cpp').exists()
    archive = subprocess.check_output([shutil.which('ar') or 'ar', 't', str(ws.build / 'libgame.a')], text=True)
    assert 'unit_b' not in archive
    assert output == '52'
    (tmp_path / 'timings.json').write_text(json.dumps(timings, indent=2) + '\n')
    print('incremental compiler fixture:', json.dumps(timings, sort_keys=True))



@pytest.mark.parametrize('change', ['translator', 'elf', 'entries', 'flags', 'environment', 'corruption', 'none'])
def test_raw_translation_reuses_exact_inputs_and_rejects_drift(tmp_path, monkeypatch, change):
    translator, elf, entries = (tmp_path / name for name in ('eerecomp', 'elf', 'entries'))
    for path in (translator, elf, entries):
        path.write_text(path.name)
    monkeypatch.delenv('PS2_EE_COUNTDOWN', raising=False)
    calls = []
    flags = []
    cache = tmp_path / 'cache'

    def run(command):
        calls.append(command)
        output = Path(command[command.index('--out') + 1])
        output.mkdir(exist_ok=True)
        (output / 'unit.cpp').write_text('|'.join(
            [translator.read_text(), elf.read_text(), entries.read_text(), *flags,
             os.environ.get('PS2_EE_COUNTDOWN', '')]))

    def build(number):
        output = tmp_path / f'run-{number}'
        result = workspace.translate_raw(translator, elf, entries, flags, output, run, cache=cache)
        return result['mode'], (output / 'unit.cpp').read_text()

    first, original = build(1)
    assert first == 'miss'
    # Mutating/removing a previous run cannot alter the retained source.
    (tmp_path / 'run-1/unit.cpp').write_text('private edit')
    shutil.rmtree(tmp_path / 'run-1')
    if change in ('translator', 'elf', 'entries'):
        (tmp_path / {'translator': 'eerecomp', 'elf': 'elf', 'entries': 'entries'}[change]).write_text('changed')
    elif change == 'flags':
        flags.append('--changed')
    elif change == 'environment':
        monkeypatch.setenv('PS2_EE_COUNTDOWN', '0')
    elif change == 'corruption':
        (cache / 'generated/unit.cpp').write_text('damaged')
    mode, content = build(2)
    assert mode == ('hit' if change == 'none' else 'miss')
    assert len(calls) == (1 if change == 'none' else 2)
    assert (content == original) == (change in ('none', 'corruption'))


def test_raw_translation_failure_cannot_publish_partial_cache(tmp_path):
    translator, elf, entries = (tmp_path / name for name in ('eerecomp', 'elf', 'entries'))
    for path in (translator, elf, entries):
        path.write_text('input')
    cache = tmp_path / 'cache'

    def fail(command):
        output = Path(command[command.index('--out') + 1])
        output.mkdir()
        (output / 'unit.cpp').write_text('partial')
        raise RuntimeError('translation failed')

    with pytest.raises(RuntimeError, match='translation failed'):
        workspace.translate_raw(translator, elf, entries, [], tmp_path / 'raw', fail, cache=cache)
    assert not (cache / 'receipt.json').exists()


def test_vulkan_shared_crate_preserves_dependency_identity_and_updates_changed_bytes(tmp_path, monkeypatch):
    spec = importlib.util.spec_from_file_location('build_vulkan_fixture', ROOT / 'tools/build_vulkan.py')
    vulkan = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(vulkan)
    first, second = tmp_path / 'checkout1', tmp_path / 'checkout2'
    crate = first / 'upstream/runtime/engine/vulkan'
    (crate / 'include/at1').mkdir(parents=True)
    (crate / 'Cargo.toml').write_text('manifest')
    (crate / 'Cargo.lock').write_text('lock')
    header = crate / 'include/at1/vulkan.h'
    header.write_text('first')
    shutil.copytree(first, second)
    target = vulkan.shared_cache_dir(tmp_path / 'cache')
    observed = []

    def cargo(command, **kwargs):
        manifest = Path(command[command.index('--manifest-path') + 1])
        source = manifest.parent / 'include/at1/vulkan.h'
        observed.append((manifest, source.stat().st_mtime_ns, source.read_text()))
        archive = target / 'release/libat1_vulkan.a'
        archive.parent.mkdir(parents=True, exist_ok=True)
        archive.write_text(source.read_text())

    monkeypatch.setattr(vulkan.subprocess, 'run', cargo)
    old = vulkan.build(project=first, target_dir=target)
    same = vulkan.build(project=second, target_dir=target)
    assert same == old
    assert observed[0] == observed[1]
    shutil.rmtree(first)
    changed = second / 'upstream/runtime/engine/vulkan/include/at1/vulkan.h'
    changed.write_text('other')
    os.utime(changed, ns=(1, 1))
    new = vulkan.build(project=second, target_dir=target)
    assert observed[2][0] == observed[0][0]
    assert observed[2][1] > observed[0][1]
    assert new != old and new.read_text() == 'other' and old.read_text() == 'first'

    sdk = tmp_path / 'sdk'
    obsolete = sdk / 'include/obsolete/header.h'
    obsolete.parent.mkdir(parents=True)
    obsolete.write_text('removed from the source tree')
    vulkan.build(project=second, target_dir=target, sdk=sdk)
    assert not obsolete.exists()
    assert (sdk / 'include/at1/vulkan.h').read_text() == 'other'


def test_native_stage_restores_current_bytes_and_rebuilds_invalid_delta(tmp_path):
    project, source = tmp_path / 'project', tmp_path / 'input'
    owner = project / 'native/owner.cpp'
    owner.parent.mkdir(parents=True)
    owner.write_bytes(b'owner v1')
    source.mkdir()
    (source / 'unit.cpp').write_bytes(b'unchanged')
    elf = tmp_path / 'elf'
    elf.write_bytes(b'ELF fixture')
    calls = []

    def build(number):
        cache = workspace.TransformCache(tmp_path / 'cache', project, project, elf)
        output = tmp_path / str(number)
        binding = tmp_path / f'binding-{number}'
        def produce():
            calls.append(number)
            output.mkdir()
            shutil.copyfile(source / 'unit.cpp', output / 'unit.cpp')
            (output / 'edited.cpp').write_bytes(owner.read_bytes())
            (output / 'receipt.json').write_text(json.dumps({
                'module': {'owner.cpp': workspace._file_sha256(owner)}}))
            binding.write_bytes(b'bound')
        cache.run('example', source, output, 'receipt.json', binding, produce)
        cache.verify()
        assert (output / 'unit.cpp').read_bytes() == (source / 'unit.cpp').read_bytes()
        assert (output / 'edited.cpp').read_bytes() == owner.read_bytes()
        assert binding.read_bytes() == b'bound'

    build(1)
    (project / 'native/unrelated.cpp').write_bytes(b'unrelated change')
    build(2)
    (tmp_path / '2/unit.cpp').write_bytes(b'edit only this run')
    owner.write_bytes(b'owner v2')
    build(3)
    (tmp_path / 'cache/example.zip').write_bytes(b'interrupted archive')
    build(4)
    (source / 'unit.cpp').write_bytes(b'changed source')
    build(5)
    build(6)
    assert calls == [1, 3, 4, 5]
