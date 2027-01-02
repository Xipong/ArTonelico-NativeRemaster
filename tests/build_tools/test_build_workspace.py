"""Exercise persistent builds with actual compiler dependencies, without retail data."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import time
import zipfile

import pytest


ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('build_workspace', ROOT / 'tools/build_workspace.py')
workspace = importlib.util.module_from_spec(spec)
spec.loader.exec_module(workspace)


def test_sync_tree_refuses_symlink_root(tmp_path):
    source, protected, staging = (tmp_path / name for name in ('source', 'protected', 'staging'))
    source.mkdir()
    protected.mkdir()
    (protected / 'existing').write_text('keep')
    try:
        staging.symlink_to(protected, target_is_directory=True)
    except OSError:
        pytest.skip('directory symlinks are unavailable')
    with pytest.raises(ValueError, match='directory is symlinked'):
        workspace.sync_tree(source, staging)
    assert (protected / 'existing').read_text() == 'keep'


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


@pytest.fixture
def native_chain(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import build_windows as build
    import aot_stage as stage_api
    from aot_stage import Compilation, RAW_RECEIPT, read_inputs, sha

    project, runtime, raw, cache = (tmp_path / name for name in ('project', 'runtime', 'raw', 'cache'))
    for path in (project, runtime, raw):
        path.mkdir()
    native = project / 'native'
    native.mkdir()
    for mode in ('one', 'two'):
        (native / (mode + '.hpp')).write_bytes(mode.encode())
    elf = tmp_path / 'boot.elf'
    elf.write_bytes(b'retail')
    (raw / 'units.hpp').write_bytes(b'header')
    (raw / 'unit_0000.cpp').write_bytes(b'unchanged')
    (raw / 'edited.cpp').write_bytes(b'before')
    (raw / 'deleted.cpp').write_bytes(b'removed entirely')
    events, fault = [], {}
    def producer(script):
        mode = script.stem.removeprefix('instrument_').removesuffix('_units')
        def transform(stage, elf):
            events.append(mode)
            if fault.get('fail') == mode:
                raise ValueError('controlled stage failure')
            content = (native / (mode + '.hpp')).read_bytes()
            files = {**stage, 'edited.cpp': content}
            if mode == 'two':
                del files['deleted.cpp']
            if fault.get('raw') == mode:
                (raw / 'edited.cpp').write_bytes(b'racing edit')
            if fault.get('helper') == mode:
                (project / 'tools/helper.py').write_text('VALUE = 2')
            return files, {'module_sources': {'native/' + mode + '.hpp': sha(content)}}
        return transform
    (project / 'tools').mkdir()
    for path in (*stage_api.AOT_TOOL_ROOTS, 'tools/build_workspace.py'):
        (project / path).parent.mkdir(parents=True, exist_ok=True)
        (project / path).write_text('# test entry point')
    (project / 'tools/native_plan.py').write_text('# test plan')
    (project / 'tools/instrument_one_units.py').write_text('import helper\n')
    (project / 'tools/helper.py').write_text('VALUE = 1\n')
    (project / 'tools/independent.py').write_text('# manual diagnostic')
    (project / 'config').mkdir()
    (project / 'config/source.json').write_text('{"value": 1}')
    (project / 'tools/instrument_two_units.py').write_text('# test producer')
    monkeypatch.setattr(stage_api, 'NATIVE_STAGES', ('one', 'two'))
    monkeypatch.setattr(stage_api, 'ELF_SHA256', sha(elf.read_bytes()))
    monkeypatch.setattr(stage_api, 'require_retail_elf', lambda data: data)
    monkeypatch.setattr(stage_api, 'source_inventory', lambda project: {
        path.relative_to(project).as_posix(): sha(path.read_bytes())
        for path in project.rglob('*') if path.is_file()})
    stage_api.write_raw_translation_receipt(raw, {'elf': sha(elf.read_bytes()), 'translator': sha(b'translator')})
    def generate(name):
        cached = workspace.TransformCache(cache, project, runtime, elf)
        output = tmp_path / name
        before = read_inputs(raw)
        original = {name: data for name, data in before.items() if name != RAW_RECEIPT}
        product = Compilation(original, json.loads(before[RAW_RECEIPT]), stage_api.source_inventory(project))
        for mode in ('one', 'two'):
            edit = producer(Path('instrument_' + mode + '_units.py'))
            product.files, product.stages[mode] = cached.run(mode, product.files,
                lambda: edit(product.files, elf))
            product.stages[mode]['native_plan'] = {
                'format': 'at1-native-plan-v1', 'translator_sha256': product.raw['inputs']['translator'],
                'instrumenter_sha256': product.sources['tools/native_plan.py']}
        if read_inputs(raw) != before:
            raise ValueError('generated input changed during translation')
        cached.verify()
        product.write(output)
        return cached, {p.name: p.read_bytes() for p in output.iterdir()}
    return generate, events, fault, native, raw, cache


def test_native_cache_rebinds_consumers_and_tracks_original_scopes(native_chain, monkeypatch, tmp_path):
    from contextlib import nullcontext
    from types import SimpleNamespace
    import aot_stage
    import native_compilation
    import native_plan

    _, events, _, native, raw, cache = native_chain
    project, elf = native.parent, tmp_path / 'boot.elf'
    translator, entries = tmp_path / 'translator', tmp_path / 'entries'
    translator.write_bytes(b'translator')
    entries.write_bytes(b'100000')
    plan_source = project / 'tools/native_plan.py'
    plan_source.write_bytes(Path(native_plan.__file__).read_bytes())
    (project / 'tools/instrument_authored_effect_units.py').write_text('# effect transform')
    screen_source = project / 'tools/instrument_screen_units.py'
    screen_source.write_text('# screen transform')
    consumer = native / 'one.hpp'
    sha = aot_stage.sha

    def plan(modes, image, *, stages):
        return b'fixed plan', {mode: {'format': 'at1-native-plan-v1',
            'module_sources': {'native/one.hpp': sha(consumer.read_bytes())}} for mode in modes}, {}

    def emit(command):
        events.append('translate')
        for flag in ('--raw-out', '--out'):
            directory = Path(command[command.index(flag) + 1])
            directory.mkdir()
            for path in raw.iterdir():
                if path.suffix in ('.hpp', '.cpp'):
                    data = path.read_bytes() if flag == '--raw-out' else b'fixed output'
                    (directory / path.name).write_bytes(data)

    def transform(files, elf, *, original):
        events.append('effect')
        return {**files, 'edited.cpp': original['edited.cpp']}, {}

    def screen(files, elf):
        events.append('screen')
        return {**files, 'screen.cpp': files['edited.cpp']}, {}

    instrumenters = {
        'instrument_authored_effect_units': SimpleNamespace(transform=transform),
        'instrument_screen_units': SimpleNamespace(transform=screen, MODULES=('native/one.hpp',)),
    }
    monkeypatch.setattr(aot_stage, 'NATIVE_STAGES', ('controller', 'authored_effect', 'screen'))
    monkeypatch.setattr(native_plan, 'plan_for', plan)
    monkeypatch.setattr(native_compilation, 'native_tool_imports', lambda _: nullcontext())
    monkeypatch.setattr(native_compilation, 'importlib', SimpleNamespace(import_module=instrumenters.__getitem__))
    # This isolated cache producer emits placeholder bytes instead of C++.
    verified = []
    def validate_boot(files, path, digest):
        assert path == elf and digest == sha(elf.read_bytes())
        verified.append(files['screen.cpp'])
    monkeypatch.setattr(native_compilation, 'validate_boot', validate_boot)

    def compile_once():
        events.clear()
        (raw / aot_stage.RAW_RECEIPT).unlink()
        aot_stage.write_raw_translation_receipt(raw, {
            'elf': sha(elf.read_bytes()), 'translator': sha(translator.read_bytes()),
            'entries': sha(entries.read_bytes()), 'flags': []})
        runtime = tmp_path / 'runtime'
        product = native_compilation.compile_native_sources(raw, elf, runtime,
            translator=translator, entries=entries, project=project, run=emit,
            cache=workspace.TransformCache(cache, project, runtime, elf))
        return product

    first = compile_once()
    assert events == ['translate', 'effect', 'screen']
    consumer.write_bytes(b'new consumer')
    warm = compile_once()
    assert not events and warm.files == first.files
    assert verified == [first.files['screen.cpp'], warm.files['screen.cpp']]
    assert warm.stages['controller']['module_sources']['native/one.hpp'] == sha(consumer.read_bytes())
    assert warm.stages['screen']['module_sources'] == {'native/one.hpp': sha(consumer.read_bytes())}
    screen_source.write_text('# revised screen transform')
    assert compile_once().files == first.files
    assert events == ['screen']
    (raw / 'edited.cpp').write_bytes(b'new scope')
    changed = compile_once()
    assert events == ['translate', 'effect', 'screen']
    assert changed.files['edited.cpp'] == changed.files['screen.cpp'] == b'new scope'


def test_compilation_requires_plan_for_every_stage_and_bound_translator(native_chain):
    import aot_stage

    generate, *_ = native_chain
    _, files = generate('product')
    record = json.loads(files[aot_stage.COMPILATION_RECEIPT])
    stage = record['stages']['two']
    plan = stage.pop('native_plan')
    with pytest.raises(ValueError, match='generator provenance drift: two'):
        aot_stage.validate_compilation_record(record)
    stage['native_plan'] = plan
    del record['raw']['inputs']['translator']
    for stage in record['stages'].values():
        del stage['native_plan']['translator_sha256']
    with pytest.raises(ValueError, match='raw producer/inventory drift'):
        aot_stage.validate_compilation_record(record)


def test_same_size_corrupt_cached_body_is_not_admitted(native_chain):
    generate, events, _, _, _, cache = native_chain
    _, cold = generate('cold')
    archive = cache / 'one.zip'
    with zipfile.ZipFile(archive) as source:
        members = {name: source.read(name) for name in source.namelist()}
    # A valid ZIP and matching metadata do not prove the bytes of its delta.
    name = 'delta/edited.cpp'
    members[name] = b'!' * len(members[name])
    with zipfile.ZipFile(archive, 'w') as destination:
        for name, body in members.items():
            destination.writestr(name, body)
    events.clear()
    repaired, final = generate('repaired')
    assert events == ['one'] and repaired.hits == ['two']
    assert cold == final


def test_native_chain_uses_same_inventory_for_cold_warm_and_selective_miss(native_chain, tmp_path):
    generate, events, fault, native, raw, cache = native_chain
    cold, first = generate('cold')
    assert events == ['one', 'two'] and not cold.hits
    assert 'deleted.cpp' not in first
    assert first['unit_0000.cpp'] == b'unchanged'
    record = json.loads(first['at1-native-compilation.json'])
    assert list(record['stages']) == ['one', 'two']
    assert not any(name.endswith('-hooks-binding.json') for name in first)
    events.clear()
    warm, second = generate('warm')
    assert not events and warm.hits == ['one', 'two'] and first == second
    assert not list(tmp_path.glob('at1-aot-*'))

    (native / 'two.hpp').write_bytes(b'edited adapter')
    partial, changed = generate('selective')
    assert events == ['two'] and partial.hits == ['one']
    assert changed['edited.cpp'] == b'edited adapter'
    assert json.loads(changed['at1-native-compilation.json'])['stages']['one'] == record['stages']['one']
    events.clear()
    (cache / 'two.zip').write_bytes(b'partial write')
    repaired, final = generate('repaired')
    assert events == ['two'] and repaired.hits == ['one'] and final == changed
    assert (raw / 'edited.cpp').read_bytes() == b'before'

    events.clear()
    archive = cache / 'one.zip'
    with zipfile.ZipFile(archive) as source:
        members = {name: source.read(name) for name in source.namelist()}
    assert 'binding' not in members and 'binding' not in json.loads(members['stage.json'])
    members['metadata.json'] += b' '
    with zipfile.ZipFile(archive, 'w') as destination:
        for name, body in members.items():
            destination.writestr(name, body)
    rebound, verified = generate('rebound')
    assert events == ['one'] and rebound.hits == ['two'] and verified == changed

    events.clear()
    with zipfile.ZipFile(archive) as source:
        members = {name: source.read(name) for name in source.namelist()}
    metadata = json.loads(members['stage.json'])
    metadata['files']['unbound.cpp'] = None
    members['stage.json'] = json.dumps(metadata).encode()
    with zipfile.ZipFile(archive, 'w') as destination:
        for name, body in members.items():
            destination.writestr(name, body)
    malformed, verified = generate('malformed')
    assert events == ['one'] and malformed.hits == ['two'] and verified == changed


@pytest.mark.parametrize('name,contents,misses', (
    ('tools/independent.py', '# harmless diagnostic change', []),
    ('tools/helper.py', 'VALUE = 2', ['one']),
    ('config/source.json', '{"value": 2}', ['one', 'two']),
    ('tools/build_workspace.py', '# changed delta implementation', ['one', 'two']),
))
def test_native_stage_cache_tracks_producers_not_the_tools_directory(native_chain, name, contents, misses):
    generate, events, _, native, _, _ = native_chain
    _, first = generate('cold')
    events.clear()
    (native.parent / name).write_text(contents)
    cache, second = generate('edited')
    assert events == misses
    assert cache.hits == [mode for mode in ('one', 'two') if mode not in misses]
    assert {k: v for k, v in second.items() if not k.endswith('.json')} == {
        k: v for k, v in first.items() if not k.endswith('.json')}


@pytest.mark.parametrize('fault_name,message', [('fail', 'controlled stage failure'),
                                               ('raw', 'generated input changed during translation')])
def test_failed_chain_publishes_neither_final_tree_nor_pending_cache(native_chain, tmp_path, fault_name, message):
    generate, events, fault, native, raw, cache = native_chain
    fault[fault_name] = 'two'
    with pytest.raises(ValueError, match=message):
        generate('failed')
    assert events == ['one', 'two']
    assert not (tmp_path / 'failed').exists()
    assert not list(cache.glob('*.zip'))


def test_changed_instrumenter_dependency_cannot_publish_new_archives(native_chain, tmp_path):
    generate, events, fault, _, _, cache = native_chain
    fault['helper'] = 'two'
    with pytest.raises(RuntimeError, match='dependencies changed during generation'):
        generate('failed')
    assert events == ['one', 'two']
    assert not (tmp_path / 'failed').exists()
    assert not list(cache.glob('*.zip'))
