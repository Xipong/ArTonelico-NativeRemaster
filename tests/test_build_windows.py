import importlib.util
import ast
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
def game_cache(fixture_repo, tmp_path):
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
    prior = tmp_path / 'prior-build'
    (prior / 'build-cache').mkdir(parents=True)
    archive = prior / 'build-cache/libps2game.a'
    archive.write_bytes(b'!<arch>\ncompiled game')
    source = module.source_identity(runtime, None)
    compile_binding = {'target': module.WINDOWS_TARGET, 'basis': 'cmake-compile-commands',
                       'units': {name: FIXTURE_FLAGS.copy() for name in ['registry.cpp', 'unit.cpp']}}
    receipt = {'status': 'built', 'platform': 'windows-x64', 'elf_sha256': module.digest(elf),
               'bootstrap_entries': {k: hex(v) for k, v in module.bootstrap_entries(elf).items()},
               'compiler': str(compiler), 'compiler_sha256': module.digest(compiler),
               'compiler_target': module.WINDOWS_TARGET, 'generated': str(old),
               'runtime_revision': source['revision'], 'runtime_source': source,
               'build_cache': {'libps2game.a': module.file_binding(archive)},
               'game_inputs': module.game_inputs(old, runtime), 'game_compile': compile_binding}
    (prior / 'build-receipt.json').write_text(json.dumps(receipt))
    return {'runtime': runtime, 'elf': elf, 'generated': new, 'old': old, 'compiler': compiler,
            'prior': prior, 'receipt': receipt, 'compile': compile_binding, 'sdk': sdk}


def admit(cache, *, patch=False):
    return module.validate_game_cache(cache['prior'], cache['runtime'], cache['elf'], cache['generated'],
                                      cache['compiler'], cache['compile'], allow_cpp_delta=patch)


def save_receipt(cache):
    (cache['prior'] / 'build-receipt.json').write_text(json.dumps(cache['receipt']))


def optional_cache(cache):
    return module.try_game_cache(cache['prior'], cache['runtime'], cache['elf'],
                                 cache['generated'], cache['compiler'], cache['compile'],
                                 allow_cpp_delta=True)


def test_optional_cache_compatible_archive_is_reused(game_cache):
    assert optional_cache(game_cache)['archive'] == game_cache['prior'] / 'build-cache/libps2game.a'


def test_optional_cache_comment_edit_is_a_miss_not_build_failure(game_cache):
    header = game_cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp'
    header.write_text('#pragma once\n// comment changed after the cached build\n')
    assert optional_cache(game_cache) is None
    assert (game_cache['prior'] / 'build-cache/libps2game.a').is_file()


def test_optional_cache_missing_prior_is_a_miss_not_build_failure(game_cache):
    (game_cache['prior'] / 'build-receipt.json').unlink()
    assert optional_cache(game_cache) is None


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
    consumer = runtime / 'runtime/src/gs/gpu/hwdraw.cpp'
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


def bind_fixture_runtime(cache):
    subprocess.run(['git', '-C', str(cache['runtime']), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(cache['runtime']), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'bound native fixture'], check=True)
    source = module.source_identity(cache['runtime'], None)
    cache['receipt'].update({'runtime_revision': source['revision'], 'runtime_source': source})
    save_receipt(cache)


def test_native_text_sources_require_canonical_ui_ownership(fixture_repo):
    assert module.validate_native_sources(fixture_repo) == {}
    with pytest.raises(ValueError, match='source missing|source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo, ui_text_hooks=True)
    expected = stage_ru_sources(fixture_repo)
    assert module.RU_NATIVE_SOURCES['native/at1_help_layout.hpp'] == 'native/at1_help_layout.hpp'
    assert module.validate_native_sources(fixture_repo) == expected
    with pytest.raises(ValueError, match='at1_system_menu'):
        module.validate_native_sources(fixture_repo, ui_text_hooks=True)
    expected.update(stage_system_sources(fixture_repo))
    assert module.validate_native_sources(fixture_repo, ui_text_hooks=True) == expected


def test_system_native_sources_do_not_require_russian_text_modules(fixture_repo):
    expected = stage_system_sources(fixture_repo)
    # The generated list must find both native producers and their shared
    # transport on the public runtime include path, independently of RU text.
    for header in ('at1_system_menu.hpp', 'at1_battle_numbers_source.hpp', 'at1_pc_settings_model.hpp'):
        assert module._NATIVE_SOURCES.direct_native_source(ROOT, fixture_repo,
            (fixture_repo/'CMakeLists.txt').read_text(), 'native/' + header) == ROOT/'native'/header
    assert not (fixture_repo/'runtime/include/at1_native_ui.hpp').exists()
    assert module._NATIVE_SOURCES.direct_cmake_source('native/at1_native_ui.hpp') in (fixture_repo/'CMakeLists.txt').read_text()
    shared = module.SYSTEM_NATIVE_SOURCES.keys() & module.RU_NATIVE_SOURCES.keys()
    assert shared <= {'native/' + name for name in module.HOST_SUPPORT_HEADERS}
    assert not any((fixture_repo / staged).exists() for staged in module.RU_NATIVE_SOURCES.values()
                   if Path(staged).name not in module.HOST_SUPPORT_HEADERS)
    assert module.validate_native_sources(fixture_repo) == expected


@pytest.mark.parametrize('missing', [False, True])
def test_system_native_sources_require_the_runtime_cmake_consumer(fixture_repo, missing):
    stage_system_sources(fixture_repo)
    cmake = fixture_repo / 'CMakeLists.txt'
    if missing:
        cmake.unlink()
    else:
        cmake.write_text('# complete pair exists but is not compiled\n')
    with pytest.raises(ValueError, match='native source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('with_ru', [False, True])
def test_system_cmake_reference_requires_both_absent_modules_even_in_clean_runtime(fixture_repo, with_ru):
    stage_system_sources(fixture_repo)
    if with_ru:
        stage_ru_sources(fixture_repo)
    cmake = fixture_repo / 'CMakeLists.txt'
    public = 'native/at1_native_ui_bridge.hpp'
    cmake.write_text(cmake.read_text().replace(module._NATIVE_SOURCES.direct_cmake_source(public), ''))
    subprocess.run(['git', '-C', str(fixture_repo), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(fixture_repo), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'unresolved System consumer'], check=True)
    assert module.source_identity(fixture_repo, None)
    with pytest.raises(ValueError, match='native source absent from runtime CMake consumer: ' + public):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('public', module.SYSTEM_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_staged_system_mirror_is_required_without_ui_or_ru(fixture_repo, public, drift):
    stage_system_sources(fixture_repo)
    staged = module.SYSTEM_NATIVE_SOURCES[public]
    if public == staged:
        if drift == 'missing':
            cmake = fixture_repo / 'CMakeLists.txt'
            cmake.write_text(cmake.read_text().replace(module._NATIVE_SOURCES.direct_cmake_source(public), ''))
            error = 'native source absent from runtime CMake consumer'
        else:
            retired = fixture_repo / module._NATIVE_SOURCES.native_mirrors(Path(public).name)[public]
            retired.parent.mkdir(parents=True, exist_ok=True)
            if drift == 'bytes':
                retired.write_bytes((ROOT / public).read_bytes() + b'// stale System module\n')
            else:
                retired.symlink_to(ROOT / public)
            error = 'retired native runtime mirror'
    else:
        path = fixture_repo / staged
        if drift == 'bytes':
            path.write_bytes(path.read_bytes() + b'// stale System module\n')
        else:
            path.unlink()
            if drift == 'symlink':
                path.symlink_to(ROOT / public)
        error = 'canonical native/runtime source'
    with pytest.raises(ValueError, match=error):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('public', module.RU_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_ru_source_is_required_and_canonical_even_without_ui_flag(fixture_repo, public, drift):
    stage_ru_sources(fixture_repo)
    staged = module.RU_NATIVE_SOURCES[public]
    if public == staged:
        if drift == 'missing':
            cmake = fixture_repo / 'CMakeLists.txt'
            cmake.write_text(cmake.read_text().replace(module._NATIVE_SOURCES.direct_cmake_source(public), ''))
            error = 'native source absent from runtime CMake consumer'
        else:
            retired = fixture_repo / module._NATIVE_SOURCES.native_mirrors(Path(public).name)[public]
            retired.parent.mkdir(parents=True, exist_ok=True)
            if drift == 'bytes':
                retired.write_bytes((ROOT / public).read_bytes() + b'// stale staged source\n')
            else:
                retired.symlink_to(ROOT / public)
            error = 'retired native runtime mirror'
    else:
        path = fixture_repo / staged
        if drift == 'bytes':
            path.write_bytes(path.read_bytes() + b'// stale staged source\n')
        else:
            path.unlink()
            if drift == 'symlink':
                path.symlink_to(ROOT / public)
        error = 'canonical native/runtime source'
    with pytest.raises(ValueError, match=error):
        module.validate_native_sources(fixture_repo)


def test_partial_ru_runtime_and_stale_core_cannot_bypass_mirror_contract(fixture_repo):
    path = fixture_repo / 'runtime/include/at1_text_heap.hpp'
    path.parent.mkdir(parents=True)
    shutil.copy2(ROOT / 'native/at1_text_heap.hpp', path)
    with pytest.raises(ValueError, match='source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo)
    path.unlink()
    stage_ru_sources(fixture_repo)
    core = fixture_repo / 'runtime/src/at1_text_overlay.cpp'
    core.parent.mkdir(parents=True, exist_ok=True)
    core.write_bytes((ROOT / 'native/at1_text_overlay.cpp').read_bytes() + b'// stale delegated UI metric adapter\n')
    with pytest.raises(ValueError, match='retired native runtime mirror'):
        module.validate_native_sources(fixture_repo)


def test_reuse_allows_runtime_gs_and_unrelated_header_edits_without_changing_prior(game_cache):
    cache = game_cache
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    (cache['runtime'] / 'source.cpp').write_text('GS implementation changed\n')
    (cache['runtime'] / 'runtime/include/ps2/system.hpp').write_text('GS/system-only ABI changed\n')
    result = admit(cache)
    assert result['archive'] == cache['prior'] / 'build-cache/libps2game.a'
    assert set(result['inputs']['runtime_headers']) == {
        'runtime/include/ps2/generated.hpp', 'runtime/include/ps2/cpu.hpp', 'runtime/include/ps2/detail/abi.hpp'}
    assert result['provenance']['compiler_verification'] == 'path-and-sha256'
    assert {p: p.read_bytes() for p in before} == before


@pytest.mark.parametrize('field,value,message', [
    ('status', 'failed', 'status=built'), ('platform', 'linux-x64', 'platform=windows-x64'),
    ('elf_sha256', '0' * 64, 'ELF'), ('bootstrap_entries', {}, 'bootstrap'),
    ('compiler', '/other/clang++.exe', 'compiler path'), ('compiler_sha256', '0' * 64, 'compiler digest'),
    ('compiler_target', 'aarch64-w64-windows-gnu', 'compiler target'),
    ('runtime_revision', '0' * 40, 'runtime revision'), ('generated', '', 'prior generated'),
    ('game_inputs', {}, 'recorded game input'), ('game_compile', {}, 'compile flags'),
])
def test_cache_rejects_receipt_binding_drift(game_cache, field, value, message):
    game_cache['receipt'][field] = value
    save_receipt(game_cache)
    with pytest.raises(ValueError, match=message):
        admit(game_cache)


@pytest.mark.parametrize('change,message', [
    ('archive', 'archive bytes'), ('compiler', 'compiler digest'), ('elf', 'ELF'),
    ('new_cpp', 'generated source/header'), ('old_cpp', 'generated source/header'),
    ('generated_header', 'generated source/header'), ('extra_cpp', 'generated source/header'),
    ('extra_header', 'generated source/header'), ('missing_cpp', 'generated source/header'),
    ('cpu', 'original compile-time runtime header'), ('transitive', 'original compile-time runtime header'),
    ('missing_header', 'missing quoted header'), ('missing_archive', 'missing/invalid input'),
    ('missing_compiler', 'missing/invalid input'), ('missing_elf', 'missing/invalid input'),
    ('missing_generated', 'missing generated input'), ('missing_receipt', 'missing/invalid input'),
])
def test_cache_rejects_tampered_and_missing_inputs(game_cache, change, message):
    cache = game_cache
    paths = {
        'archive': cache['prior'] / 'build-cache/libps2game.a', 'compiler': cache['compiler'], 'elf': cache['elf'],
        'new_cpp': cache['generated'] / 'unit.cpp', 'old_cpp': cache['old'] / 'unit.cpp',
        'generated_header': cache['generated'] / 'units.hpp', 'extra_cpp': cache['generated'] / 'extra.cpp',
        'extra_header': cache['generated'] / 'extra.hpp', 'missing_cpp': cache['generated'] / 'unit.cpp',
        'cpu': cache['runtime'] / 'runtime/include/ps2/cpu.hpp',
        'transitive': cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp',
        'missing_header': cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp',
        'missing_archive': cache['prior'] / 'build-cache/libps2game.a', 'missing_compiler': cache['compiler'],
        'missing_elf': cache['elf'], 'missing_receipt': cache['prior'] / 'build-receipt.json',
    }
    if change == 'missing_generated':
        shutil.rmtree(cache['old'])
    elif change.startswith('missing_'):
        paths[change].unlink()
    else:
        with paths[change].open('ab') as stream:
            stream.write(b'// tampered bytes\n')
    with pytest.raises(ValueError, match=message):
        admit(cache)


def test_cache_compares_original_git_header_bytes_not_two_current_worktree_reads(game_cache):
    cache = game_cache
    header = cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp'
    header.write_text('// changed after game was compiled\n')
    # Even replacing metadata with today's self-consistent closure cannot make
    # today's bytes the original compile-time bytes from the old Git base.
    cache['receipt']['game_inputs'] = module.game_inputs(cache['old'], cache['runtime'])
    save_receipt(cache)
    with pytest.raises(ValueError, match='original compile-time runtime header'):
        admit(cache)


def test_cache_honors_original_modified_header_hash(game_cache):
    cache = game_cache
    header = cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp'
    header.write_text('// reviewed compile-time dirty header\n')
    cache['receipt']['runtime_source']['modified_files'] = {
        'runtime/include/ps2/detail/abi.hpp': module.digest(header)}
    cache['receipt']['game_inputs'] = module.game_inputs(cache['old'], cache['runtime'])
    save_receipt(cache)
    assert admit(cache)['inputs'] == cache['receipt']['game_inputs']
    header.write_text('// subsequent dirty edit must not be blessed\n')
    with pytest.raises(ValueError, match='original modified runtime header'):
        admit(cache)


def test_missing_original_git_base_fails_clearly(game_cache):
    game_cache['receipt']['runtime_revision'] = '0' * 40
    game_cache['receipt']['runtime_source']['revision'] = '0' * 40
    save_receipt(game_cache)
    with pytest.raises(ValueError, match='missing original runtime Git base'):
        admit(game_cache)


@pytest.mark.parametrize('change', ['flags', 'target', 'missing_unit', 'extra_unit'])
def test_cache_rejects_real_compile_contract_changes(game_cache, change):
    if change == 'flags':
        game_cache['compile']['units']['unit.cpp'] += ['-ffast-math']
    elif change == 'target':
        game_cache['compile']['target'] = 'aarch64-w64-windows-gnu'
    elif change == 'missing_unit':
        del game_cache['compile']['units']['unit.cpp']
    else:
        game_cache['compile']['units']['extra.cpp'] = []
    with pytest.raises(ValueError, match='compile flags/target|compiler target'):
        admit(game_cache)


@pytest.mark.parametrize('patch', [False, True])
def test_path_only_cache_receipts_are_retired(game_cache, patch):
    del game_cache['receipt']['compiler_sha256']
    save_receipt(game_cache)
    with pytest.raises(ValueError, match='retired path-only cache receipt'):
        admit(game_cache, patch=patch)


@pytest.mark.parametrize('directive,message', [
    ('#include "missing.hpp"\n', 'missing quoted header'),
    ('#define HEADER "ps2/generated.hpp"\n#include HEADER\n', 'unbound macro include'),
    ('#include "../../outside.hpp"\n', 'missing quoted header'),
])
def test_unresolved_include_dependencies_fail_closed(game_cache, directive, message):
    (game_cache['generated'] / 'extra.hpp').write_text(directive)
    with pytest.raises(ValueError, match=message):
        module.game_inputs(game_cache['generated'], game_cache['runtime'])


def test_aot_engine_source_headers_are_bound_transitively(game_cache):
    generated, runtime = game_cache['generated'], game_cache['runtime']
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


def test_aot_canonical_headers_use_real_include_order_and_bind_history(game_cache, tmp_path):
    generated, runtime = game_cache['generated'], game_cache['runtime']
    native = tmp_path / 'native'
    native.mkdir()
    (generated / 'scene.hpp').write_text('#include "at1_scene_lists.hpp"\n')
    (native / 'at1_scene_lists.hpp').write_text('#include "scene_detail.hpp"\n')
    (native / 'scene_detail.hpp').write_text('// canonical sibling\n')
    (runtime / 'runtime/include/scene_detail.hpp').write_text('// different search root\n')
    with pytest.raises(ValueError, match='missing quoted header at1_scene_lists.hpp'):
        module.game_inputs(generated, runtime, native_root=native)
    (runtime/'CMakeLists.txt').write_text('target_include_directories(ps2runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include" "${AT1_NATIVE_SOURCE_DIR}")\n')
    current = module.game_inputs(generated, runtime, native_root=native)
    headers = current['runtime_headers']
    assert {'native/at1_scene_lists.hpp', 'native/scene_detail.hpp'} <= headers.keys()
    assert 'runtime/include/scene_detail.hpp' not in headers
    helper = module.source_tree_binding()
    source = helper.validate(runtime, helper.capture(runtime))
    assert module.game_inputs(generated, runtime, source, native_root=native,
                              original_native_headers=headers) == current
    (native / 'scene_detail.hpp').write_text('// changed canonical sibling\n')
    with pytest.raises(ValueError, match='original native header unavailable/content drift'):
        module.game_inputs(generated, runtime, source, native_root=native,
                           original_native_headers=headers)
    write_compile_database(tmp_path, generated, runtime / 'runtime/include', game_cache['compiler'],
                           flags=[*FIXTURE_FLAGS, '-I' + str(native)])
    plan = module.game_compile_commands(tmp_path, str(generated), str(runtime / 'runtime/include'),
                                        str(game_cache['compiler']), module.WINDOWS_TARGET,
                                        native_windows=str(native))
    assert all('-I$NATIVE_INCLUDE' in flags for flags in plan['units'].values())


def write_compile_database(build, generated, include, compiler, flags=None, imported=False, archive=''):
    entries = []
    if not imported:
        for source in sorted(generated.glob('*.cpp')):
            actual_flags = [item.replace('$GENERATED', str(generated)).replace('$RUNTIME_INCLUDE', str(include))
                            for item in (flags or FIXTURE_FLAGS)]
            entries.append({'file': str(source), 'directory': str(build),
                            'command': ' '.join([str(compiler), *actual_flags,
                                                 '-o', f'CMakeFiles/ps2game.dir/{source.name}.obj', '-c', str(source)])})
    entries.append({'file': str(ROOT / 'native/port_launcher.cpp'), 'directory': str(build),
                    'command': str(compiler) + ' -DAT1_EMBEDDED_PLAYER -c port_launcher.cpp'})
    (build / 'compile_commands.json').write_text(json.dumps(entries))
    (build / 'CMakeCache.txt').write_text('PS2_GAME_LIB:FILEPATH=' + archive + '\n')
    edges = [f'build CMakeFiles/ps2game.dir/{p.name}.obj: CXX_COMPILER__ps2game_Release {p}\n'
             for p in sorted(generated.glob('*.cpp'))] if not imported else []
    edges.append(f'build ps2run.exe: CXX_EXECUTABLE_LINKER__ps2run_Release main.obj port_launcher.cpp.obj | {archive}\n'
                 f'  LINK_LIBRARIES = {archive}\n\n')
    (build / 'build.ninja').write_text(''.join(edges))


def test_actual_cmake_compile_commands_bind_per_unit_flags_and_target(game_cache, tmp_path):
    cache = game_cache
    write_compile_database(tmp_path, cache['generated'], cache['runtime'] / 'runtime/include', cache['compiler'])
    actual = module.game_compile_commands(tmp_path, str(cache['generated']), str(cache['runtime'] / 'runtime/include'),
                                          str(cache['compiler']), module.WINDOWS_TARGET)
    assert actual == cache['compile']


API_MODES = {'fastboot', 'dialogue_pointer', 'pointer', 'recipe_pointer', 'menu_keyboard', 'battle_pointer', 'save_backgrounds'}


def expected_transform_events():
    return [event for mode, _ in module.NATIVE_TRANSFORMS
            for event in ([mode + '-api'] if mode in API_MODES else [mode + '-snapshot', mode + '-apply'])]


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
                 'runtime/include/ps2/recipe_pointer_setter.hpp', 'runtime/include/ps2/items_target_setter.hpp',
                 'runtime/include/ps2/battle_pointer_setter.hpp', 'runtime/include/ps2/native_video.hpp',
                 'runtime/src/at1_encounter_gauge.cpp', 'runtime/include/at1_inventory_quantity.hpp',
                 'runtime/src/gs/gpu/hwdraw.wgsl'):
        target = runtime / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((original / name).read_bytes())
    subprocess.run(['git', '-C', str(runtime), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Test fixture', '-c',
                    'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'complete native fixture'], check=True)


def test_windows_profile_requires_canonical_panorama_adapter(fixture_repo):
    stage_complete_native_runtime(fixture_repo)
    public = 'native/at1_widescreen.hpp'
    profile = dict(ui_text_hooks=True, name_text_hooks=True,
                   battle_pointer_hooks=True, texture_label_hooks=True)
    canonical = module.validate_native_sources(fixture_repo, **profile)
    assert canonical[public] == module.digest(ROOT / public)
    cmake = fixture_repo / 'CMakeLists.txt'
    cmake.write_text(cmake.read_text().replace(module._NATIVE_SOURCES.direct_cmake_source(public), ''))
    with pytest.raises(ValueError, match='source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo, **profile)


@pytest.mark.parametrize('name', ['at1_fastboot.cpp', 'at1_fastboot.hpp', 'at1_widescreen.cpp', 'at1_widescreen.hpp', 'at1_desktop_pointer.cpp', 'at1_battle_pointer.cpp',
                                  'at1_text_bootstrap.cpp', 'at1_text_overlay.cpp',
                                  'at1_font_raster.cpp', 'at1_story_controls.cpp', 'at1_scene_lists.hpp'])
def test_windows_profile_refuses_retired_source_mirror(fixture_repo, name):
    stage_complete_native_runtime(fixture_repo)
    profile = dict(ui_text_hooks=True, name_text_hooks=True,
                   battle_pointer_hooks=True, texture_label_hooks=True)
    public = 'native/' + name
    assert module.validate_native_sources(fixture_repo, **profile)[public] == module.digest(ROOT / public)
    retired = fixture_repo / module._NATIVE_SOURCES.native_mirrors(name)[public]
    retired.write_bytes((ROOT / public).read_bytes())
    with pytest.raises(ValueError, match='retired native runtime mirror'):
        module.validate_native_sources(fixture_repo, **profile)


def install_fake_windows_boundary(cache, tmp_path, monkeypatch, *, ignore_import=False, tamper_on_build=None,
                                  changed=False, fail_delta=False, omit_link=False, ar_tamper=False,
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
    for name in ['cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe', 'ninja-windows/ninja.exe',
                 'ps2-native-deps/windows-x64/wgpu-native/lib/libwgpu_native.a',
                 'ps2-native-deps/windows-x64/sdl2/bin/SDL2.dll']:
        path = sdk / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b'shared synthetic dependency')
    translator = tmp_path / 'eerecomp'
    translator.write_bytes(b'synthetic translator')
    (cache['compiler'].parent / 'llvm-ar.exe').write_bytes(b'synthetic archiver')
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
        if command[0] == str(translator):
            events.append('translate')
            translated = Path(command[command.index('--out') + 1])
            for source in (translation_source or cache['old']).iterdir():
                shutil.copy2(source, translated / source.name)
            if changed:
                with (translated / 'unit.cpp').open('a') as stream:
                    stream.write('// changed root unit\n')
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
                        for public in (*module.SYSTEM_NATIVE_SOURCES, 'native/at1_deferred_enter.hpp',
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
            if cwd.name == 'delta':
                marker = cwd / '.native-preflight-directory-marker'
                if '--build' in shell:
                    assert marker.read_text() == 'native preflight directory holder'
                    assert '-E rm -f CMakeCache.txt' in shell
                else:
                    marker.write_text('native preflight directory holder')
            if ' -S ' in shell:
                importing = '-DPS2_GAME_LIB=' in shell and '-DPS2_GAME_LIB= ' not in shell
                events.append('configure-import' if importing else 'configure-full')
                archive = shell.split('-DPS2_GAME_LIB=', 1)[1].split(' ', 1)[0].rstrip(')') if importing else ''
                configured_runtime = Path(shell.split(' -S ', 1)[1].split(' ', 1)[0])
                configured_generated = Path(shell.split('-DPS2_GENERATED=', 1)[1].split(' ', 1)[0])
                write_compile_database(cwd, configured_generated, configured_runtime / 'runtime/include', cache['compiler'],
                                       imported=importing and not ignore_import, archive=archive)
                if omit_link and importing:
                    (cwd / 'build.ninja').write_text('build ps2run.exe: CXX_EXECUTABLE_LINKER__Release main.obj\n\n')
            if ' -E copy compile_commands.json build.ninja ' in shell:
                capture = Path(shell.split(' -E copy compile_commands.json build.ninja ', 1)[1].split(' && ', 1)[0])
                assert capture != cwd and ' -S ' in shell and '--build' in shell
                assert shell.index(' -S ') < shell.index(' -E copy ') < shell.index('--build')
                for name in ('compile_commands.json', 'build.ninja'):
                    shutil.copy2(cwd / name, capture / name)
            if '--build' in shell:
                if cwd.name == 'delta':
                    events.append('delta-build')
                    if fail_delta:
                        return subprocess.CompletedProcess(command, 1)
                    targets = shell.split('--target ', 1)[1].split(')', 1)[0].split()
                    for target in targets:
                        path = cwd / target
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(b'compiled:' + (new / path.name.removesuffix('.obj')).read_bytes())
                    return subprocess.CompletedProcess(command, 0)
                events.append('build')
                (cwd / 'ps2run.exe').write_bytes(b'new runtime executable')
                (cwd / 'libps2runtime.a').write_bytes(b'new runtime archive')
                if not (cwd / 'validated-libps2game.a').exists():
                    (cwd / 'libps2game.a').write_bytes(b'newly compiled generated game')
                if tamper_on_build:
                    tamper_on_build(cwd, new)
            if ' rcs ' in shell:
                events.append('archive-patch')
                paths = shell.split(' rcs ', 1)[1].split(')', 1)[0].split()
                archive, *objects = map(Path, paths)
                members = dict(read_fixture_archive(archive))
                for obj in objects:
                    members[obj.name] = obj.read_bytes() + (b'tamper' if ar_tamper else b'')
                archive.write_bytes(fixture_archive(list(members.items())))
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
            if mode in ('battle_pointer', 'menu_keyboard', 'save_backgrounds'):
                (target / dict(module.NATIVE_TRANSFORMS)[mode]).write_text(json.dumps(result))
            return result
        monkeypatch.setattr(module, 'apply_api_transform', api)

    monkeypatch.setattr(module.subprocess, 'check_output', output)
    monkeypatch.setattr(module.subprocess, 'run', run)
    argv = ['build_windows.py', '--runtime', str(cache['runtime']), '--translator', str(translator),
            '--elf', str(cache['elf']), '--generated', str(new), '--destination', str(destination),
            '--sdk-root', str(sdk)]
    if not build_cache:
        # Existing archive-contract cases deliberately exercise the cold path.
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
def test_persistent_workspace_survives_agent_cleanup_and_retains_objects(game_cache, tmp_path, monkeypatch, custom_cache):
    argv, events, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch, build_cache=True)
    argv += ['--jobs', '5']
    cache_root = tmp_path / 'durable-cache' if custom_cache else game_cache['sdk'] / 'at1-build-cache'
    if custom_cache:
        argv += ['--cache-dir', str(cache_root)]
    assert module.main() == 0
    first = json.loads((destination / 'build-receipt.json').read_text())
    workspace = Path(first['build_workspace']['path'])
    assert workspace.parent == cache_root
    assert first['build_workspace']['mode'] == 'incremental'
    assert first['game_cache']['mode'] == 'incremental'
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
    assert second['build_workspace']['synced']['runtime']['copied'] == 0
    assert second['build_workspace']['synced']['generated']['copied'] == 0
    assert generated.stat().st_mtime_ns == old_mtime
    assert objects.read_bytes() == b'compiled object retained across agent runs'
    assert ninja_log.read_bytes() == b'prior Ninja build history'
    native_commands = [command[-1] for command in second['commands'] if command[0].endswith('/cmd.exe')]
    assert len(native_commands) == 1
    assert any('-E rm -f CMakeCache.txt' in command and ' -S ' in command and '--parallel 5' in command
               for command in native_commands)


@pytest.mark.parametrize('change', ['runtime', 'generated', 'removed_generated', 'compiler'])
def test_persistent_workspace_stages_current_inputs_and_separates_compilers(game_cache, tmp_path, monkeypatch, change):
    argv, _, destination, _ = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch, build_cache=True)
    assert module.main() == 0
    first = json.loads((destination / 'build-receipt.json').read_text())
    first_workspace = Path(first['build_workspace']['path'])
    old_generated_mtime = (first_workspace / 'generated/unit.cpp').stat().st_mtime_ns
    if change == 'runtime':
        changed = game_cache['runtime'] / 'source.cpp'
        changed.write_text('updated runtime implementation\n')
        subprocess.run(['git', '-C', str(game_cache['runtime']), 'add', 'source.cpp'], check=True)
        subprocess.run(['git', '-C', str(game_cache['runtime']), '-c', 'user.name=Test fixture',
                        '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'runtime edit'], check=True)
    elif change == 'generated':
        (game_cache['old'] / 'unit.cpp').write_text('#include "units.hpp"\nint game() { return 43; }\n')
    elif change == 'removed_generated':
        (game_cache['old'] / 'registry.cpp').unlink()
    else:
        game_cache['compiler'].write_bytes(b'new compiler version at the same path')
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
            assert current['build_workspace']['synced']['runtime']['copied'] == 1
        elif change == 'generated':
            assert 'return 43' in (workspace / 'generated/unit.cpp').read_text()
            assert current['build_workspace']['synced']['generated']['copied'] == 1
            assert current['build_workspace']['synced']['runtime']['copied'] == 0
        else:
            assert not (workspace / 'generated/registry.cpp').exists()
            assert 'registry.cpp' not in current['game_compile']['units']


@pytest.mark.parametrize('reuse', [False, True])
def test_main_producer_to_cmake_consumer_and_successive_cache_reuse(game_cache, tmp_path, monkeypatch, reuse):
    cache = game_cache
    old_receipt = (cache['prior'] / 'build-receipt.json').read_bytes()
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch)
    if reuse:
        argv.extend(['--game-cache', str(cache['prior'])])
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    assert receipt['status'] == 'built'
    assert receipt['build_profile'] == 'at1-native-pc-v1'
    assert [name.removesuffix('_hooks') for name in receipt if name.endswith('_hooks')] == [mode for mode, _ in module.NATIVE_TRANSFORMS]
    assert receipt['compiler_sha256'] == module.digest(cache['compiler'])
    assert receipt['compiler_target'] == module.WINDOWS_TARGET
    assert receipt['game_compile'] == cache['compile']
    assert '-DCMAKE_OBJECT_PATH_MAX=160' in receipt['mapped_configure']
    assert receipt['game_inputs'] == cache['receipt']['game_inputs']
    expected_configures = ['configure-full', 'configure-import', 'configure-import'] if reuse else ['configure-full']
    assert events == ['translate', *expected_transform_events(), *expected_configures, 'build']
    assert receipt['game_cache']['mode'] == ('reused' if reuse else 'compiled')
    archive_bytes = (destination / 'build-cache/libps2game.a').read_bytes()
    assert archive_bytes == (b'!<arch>\ncompiled game' if reuse else b'newly compiled generated game')
    if reuse:
        staged = tmp_path / 'obj/w/validated-libps2game.a'
        assert '-DPS2_GAME_LIB=' + str(staged) in receipt['mapped_configure']
        assert not (tmp_path / 'obj/w/libps2game.a').exists()  # imported target creates no output archive
    assert module.validate_game_cache(destination, cache['runtime'], cache['elf'], cache['generated'],
                                      cache['compiler'], cache['compile'])['archive_binding'] == receipt['build_cache']['libps2game.a']
    assert (cache['prior'] / 'build-receipt.json').read_bytes() == old_receipt
    assert (out / 'build-receipt.json').read_bytes() == (destination / 'build-receipt.json').read_bytes()


@pytest.mark.parametrize('mode', ['fastboot', 'menu_keyboard'])
def test_mandatory_api_refusal_prevents_compilation_and_publication(game_cache, tmp_path, monkeypatch, mode):
    _, events, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch)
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


@pytest.mark.parametrize('failure', ['tampered_archive', 'ignored_import'])
def test_main_requested_bad_cache_never_falls_back_to_full_compile(game_cache, tmp_path, monkeypatch, failure):
    argv, events, destination, out = install_fake_windows_boundary(
        game_cache, tmp_path, monkeypatch, ignore_import=failure == 'ignored_import')
    argv.extend(['--game-cache', str(game_cache['prior'])])
    if failure == 'tampered_archive':
        (game_cache['prior'] / 'build-cache/libps2game.a').write_bytes(b'tampered')
    with pytest.raises(ValueError, match='archive bytes|did not consume PS2_GAME_LIB'):
        module.main()
    assert 'build' not in events
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('tamper', ['compiler', 'generated', 'archive', 'compile_contract'])
def test_main_refuses_changed_inputs_during_execution(game_cache, tmp_path, monkeypatch, tamper):
    def change(build, generated):
        if tamper == 'compile_contract':
            write_compile_database(build, generated, game_cache['runtime'] / 'runtime/include', game_cache['compiler'])
            return
        path = {'compiler': game_cache['compiler'], 'generated': generated / 'unit.cpp',
                'archive': build / 'validated-libps2game.a'}[tamper]
        path.write_bytes(path.read_bytes() + b'// racing edit\n')
    argv, events, destination, out = install_fake_windows_boundary(
        game_cache, tmp_path, monkeypatch, tamper_on_build=change)
    argv.extend(['--game-cache', str(game_cache['prior'])])
    with pytest.raises(RuntimeError, match='changed during native compilation'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


def test_normal_build_rejects_compile_plan_changed_after_configure(game_cache, tmp_path, monkeypatch):
    def regenerate(build, generated):
        database = build / 'compile_commands.json'
        entries = json.loads(database.read_text())
        next(entry for entry in entries if entry['file'] == str(generated / 'unit.cpp'))['command'] += ' -DFLAG_DRIFT'
        database.write_text(json.dumps(entries))

    _, events, destination, out = install_fake_windows_boundary(
        game_cache, tmp_path, monkeypatch, tamper_on_build=regenerate)
    with pytest.raises(RuntimeError, match='generated game compile contract changed'):
        module.main()
    assert events.count('configure-full') == 1
    assert not destination.exists()
    receipt = json.loads((out / 'build-receipt.json').read_text())
    assert receipt['game_compile'] == game_cache['compile']
    assert receipt['status'] == 'failed'


def test_real_cmake_import_consumes_game_archive_without_compiling_generated_units(game_cache, tmp_path):
    """Small host-only producer → imported CMake consumer; no Windows/game build."""
    cmake, compiler = shutil.which('cmake'), shutil.which('clang++') or shutil.which('g++')
    if not (cmake and compiler and shutil.which('make')):
        pytest.skip('focused integration needs CMake, a host C++20 compiler and make')
    cache = game_cache
    runtime = cache['runtime']
    (runtime / 'source.cpp').write_text('int runtime_value() { return 7; }\n')
    (runtime / 'main.cpp').write_text(
        '#include <cstdio>\nint game(); int runtime_value();\n'
        'int main() { std::printf("%d %d\\n", game(), runtime_value()); }\n')
    (runtime / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(cache_consumer CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(PS2_GAME_LIB "" CACHE FILEPATH "validated game archive")
add_library(ps2runtime STATIC source.cpp)
target_include_directories(ps2runtime PUBLIC "${CMAKE_SOURCE_DIR}/runtime/include")
target_compile_definitions(ps2runtime PUBLIC PS2_GPU)
if(PS2_GAME_LIB)
  add_library(ps2game STATIC IMPORTED)
  set_target_properties(ps2game PROPERTIES IMPORTED_LOCATION "${PS2_GAME_LIB}")
  target_link_libraries(ps2game INTERFACE ps2runtime)
else()
  file(GLOB units "${PS2_GENERATED}/*.cpp")
  add_library(ps2game STATIC ${units})
  target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
  target_link_libraries(ps2game PUBLIC ps2runtime)
  target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
endif()
add_executable(ps2run main.cpp)
target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
''')
    first, second = tmp_path / 'host-producer', tmp_path / 'host-consumer'

    def configure(build, archive=''):
        subprocess.run([cmake, '-S', str(runtime), '-B', str(build), '-G', 'Unix Makefiles',
                        '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_CXX_COMPILER=' + compiler,
                        '-DCMAKE_CXX_FLAGS=-ffp-contract=off', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
                        '-DPS2_GENERATED=' + str(cache['generated']), '-DPS2_GAME_LIB=' + str(archive)],
                       check=True, capture_output=True, text=True)

    configure(first)
    contract = module.game_compile_commands(first, str(cache['generated']), str(runtime / 'runtime/include'),
                                            compiler, 'host-only-fixture')
    assert set(contract['units']) == {'unit.cpp', 'registry.cpp'}
    assert all(set(flags) == set(FIXTURE_FLAGS) for flags in contract['units'].values())
    subprocess.run([cmake, '--build', str(first), '--target', 'ps2run', '--parallel', '2'],
                   check=True, capture_output=True, text=True)
    assert subprocess.check_output([str(first / 'ps2run')], text=True).strip() == '42 7'
    original_archive = module.file_binding(first / 'libps2game.a')
    (runtime / 'source.cpp').write_text('int runtime_value() { return 8; }\n')
    configure(second, first / 'libps2game.a')
    assert not module.game_compile_commands(second, str(cache['generated']), str(runtime / 'runtime/include'),
                                             compiler, 'host-only-fixture')['units']
    subprocess.run([cmake, '--build', str(second), '--target', 'ps2run', '--parallel', '2'],
                   check=True, capture_output=True, text=True)
    assert subprocess.check_output([str(second / 'ps2run')], text=True).strip() == '42 8'
    assert module.file_binding(first / 'libps2game.a') == original_archive
    assert not (second / 'libps2game.a').exists()
    assert not list(second.rglob('unit.cpp.o'))


def test_real_windows_producer_patch_and_imported_runtime_consumer(game_cache, tmp_path, monkeypatch):
    """Actual Windows CMake/Ninja/clang/llvm-ar through main; no game or window."""
    sdk = Path('/home/xipong/agent-work-main/toolchains')
    compiler = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
    if not compiler.is_file() or not Path('/mnt/c/Windows/System32/cmd.exe').is_file():
        pytest.skip('requires existing WSL Windows SDK (never installs one)')
    cache, runtime = game_cache, game_cache['runtime']
    template = cache['old']
    # The tiny game has no retail hooks. Substitute only the source/producer
    # boundary; compilation, compile plans, archive admission/patching, link
    # publication and execution below all use the real Windows toolchain.
    monkeypatch.setattr(module, 'validate_native_sources', lambda *_a, **_k: {})
    monkeypatch.setattr(module, 'validate_texture_label_receipt', lambda *_a, **_k: {})
    monkeypatch.setattr(module, 'validate_ui_profile_receipt', lambda *_a, **_k: {})
    monkeypatch.setattr(module, 'validate_slice_receipts', lambda *_a, **_k: {})
    monkeypatch.setattr(module, 'NATIVE_TRANSFORMS', (('fastboot', 'fixture-transform.json'),))

    def stage_generated(_script, source, destination, _elf, **_options):
        shutil.copytree(source, destination)
        return {'fixture_transform': 'identity'}

    monkeypatch.setattr(module, 'apply_api_transform', stage_generated)
    (template / 'registry.cpp').write_text('#include "units.hpp"\nint stable() { return 7; }\n')
    (runtime / 'source.cpp').write_text('int runtime_value() { return 7; }\n')
    (runtime / 'port_launcher.cpp').write_text(
        '#include <cstdio>\nint game(); int stable(); int runtime_value();\n'
        'int main() { std::printf("%d %d %d\\n", game(), stable(), runtime_value()); }\n')
    (runtime / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(tiny_windows_patch CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(PS2_GAME_LIB "" CACHE FILEPATH "validated game archive")
add_link_options(-static)
add_library(ps2runtime STATIC source.cpp)
target_include_directories(ps2runtime PUBLIC "${CMAKE_SOURCE_DIR}/runtime/include")
target_compile_definitions(ps2runtime PUBLIC PS2_GPU)
if(PS2_GAME_LIB)
  add_library(ps2game STATIC IMPORTED)
  set_target_properties(ps2game PROPERTIES IMPORTED_LOCATION "${PS2_GAME_LIB}")
  target_link_libraries(ps2game INTERFACE ps2runtime)
else()
  file(GLOB units "${PS2_GENERATED}/*.cpp")
  add_library(ps2game STATIC ${units})
  target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
  target_link_libraries(ps2game PUBLIC ps2runtime)
  target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
endif()
add_executable(ps2run port_launcher.cpp)
target_compile_definitions(ps2run PRIVATE AT1_EMBEDDED_PLAYER)
target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
''')
    subprocess.run(['git', '-C', str(runtime), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Test fixture', '-c', 'user.email=fixture@example.invalid',
                    'commit', '-q', '-m', 'tiny Windows consumer'], check=True)
    translator = tmp_path / 'tiny-translator'
    translator.write_text('#!/usr/bin/python3\nimport pathlib,sys,shutil\n'
                          f'source=pathlib.Path({str(template)!r})\n'
                          'out=pathlib.Path(sys.argv[sys.argv.index("--out")+1])\n'
                          'for p in source.iterdir(): shutil.copy2(p,out/p.name)\n')
    translator.chmod(0o755)

    def build(label, prior=None):
        root = tmp_path / label
        (root / 'obj').mkdir(parents=True)
        (root / 'out').mkdir()
        for key, path in [('AGENT_OBJ_DIR', root / 'obj'), ('AGENT_OUT_DIR', root / 'out'), ('AGENT_RUN_DIR', root)]:
            monkeypatch.setenv(key, str(path))
        argv = ['build_windows.py', '--runtime', str(runtime), '--translator', str(translator),
                '--elf', str(cache['elf']), '--generated', str(root / 'generated'),
                '--destination', str(root / 'published'), '--sdk-root', str(sdk), '--jobs', '2', '--no-build-cache']
        if prior:
            argv += ['--game-cache-patch', str(prior)]
        monkeypatch.setattr(sys, 'argv', argv)
        assert module.main() == 0
        executable = root / 'published/ArTonelico.exe'
        result = subprocess.check_output(['/mnt/c/Windows/System32/cmd.exe', '/d', '/c', module.winpath(executable)],
                                         text=True).strip()
        receipt = json.loads((root / 'published/build-receipt.json').read_text())
        return root, receipt, result

    first, old_receipt, result = build('producer')
    assert result == '42 7 7'
    prior = first / 'published'
    before = {p: p.read_bytes() for p in prior.rglob('*') if p.is_file()}
    (template / 'unit.cpp').write_text('#include "units.hpp"\nint game() { return 43; }\n')
    (runtime / 'source.cpp').write_text('int runtime_value() { return 8; }\n')
    # A new reviewed runtime implementation is legal; old generated ABI is not changed.
    subprocess.run(['git', '-C', str(runtime), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Test fixture', '-c', 'user.email=fixture@example.invalid',
                    'commit', '-q', '-m', 'runtime-only revision'], check=True)
    second, new_receipt, result = build('patched', prior)
    assert result == '43 7 8'
    patch = new_receipt['game_cache']
    assert patch['rebuilt_units'] == ['unit.cpp']
    assert patch['reused_units'] == ['registry.cpp']
    assert patch['objects']['unit.cpp']['prior'] != patch['objects']['unit.cpp']['result']
    assert patch['objects']['registry.cpp']['prior'] == patch['objects']['registry.cpp']['result']
    delta_objects = sorted(p.relative_to(second / 'obj/delta').as_posix()
                           for p in (second / 'obj/delta/CMakeFiles/ps2game.dir').rglob('*.obj'))
    assert delta_objects == [patch['objects']['unit.cpp']['target']]
    assert Path(delta_objects[0]).name == 'unit.cpp.obj'
    assert not list((second / 'obj/w').rglob('unit.cpp.obj'))
    assert not list((second / 'obj/w').rglob('registry.cpp.obj'))
    assert not (second / 'obj/w/libps2game.a').exists()
    assert {p: p.read_bytes() for p in before} == before
    assert new_receipt['game_compile'] == old_receipt['game_compile']
    # Optional retained evidence is compact; all executables/objects remain disposable.
    evidence = Path(__import__('os').environ.get('AT_PATCH_EVIDENCE', str(second / 'evidence.json')))
    evidence.write_text(json.dumps({'producer_stdout': '42 7 7', 'patched_stdout': result,
                                   'delta_objects': delta_objects, 'game_cache': patch,
                                   'game_compile': new_receipt['game_compile']}, indent=2) + '\n')


def fixture_archive(members):
    def record(name, payload):
        return (f'{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(payload):<10}`\n'.encode('ascii')
                + payload + (b'\n' if len(payload) % 2 else b''))
    strings, entries = b'', []
    for name, payload in members:
        entries.append(record('/' + str(len(strings)), payload))
        strings += name.encode('ascii') + b'\0'
    return b'!<arch>\n' + record('//', strings) + b''.join(entries)


def read_fixture_archive(path):
    data, at, strings, members = path.read_bytes(), 8, b'', []
    while at < len(data):
        name = data[at:at + 16].decode().strip()
        size = int(data[at + 48:at + 58])
        payload = data[at + 60:at + 60 + size]
        if name == '//':
            strings = payload
        else:
            members.append((strings[int(name[1:]):].split(b'\0')[0].decode(), payload))
        at += 60 + size + size % 2
    return members


def prepare_patch_archive(cache, members=None):
    archive = cache['prior'] / 'build-cache/libps2game.a'
    archive.write_bytes(fixture_archive(members if members is not None else [
        ('registry.cpp.obj', b'original stable registry object'), ('unit.cpp.obj', b'original changed unit object')]))
    cache['receipt']['build_cache']['libps2game.a'] = module.file_binding(archive)
    save_receipt(cache)


@pytest.mark.parametrize('changed', [False, True])
def test_main_patches_exact_changed_objects_and_binds_consumer(game_cache, tmp_path, monkeypatch, changed):
    cache = game_cache
    prepare_patch_archive(cache)
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch, changed=changed)
    argv += ['--game-cache-patch', str(cache['prior'])]
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    patch = receipt['game_cache']
    assert patch['mode'] == 'patched'
    assert patch['rebuilt_units'] == (['unit.cpp'] if changed else [])
    assert patch['reused_units'] == (['registry.cpp'] if changed else ['registry.cpp', 'unit.cpp'])
    assert ('delta-build' in events) == bool(changed)
    assert ('archive-patch' in events) == bool(changed)
    assert patch['objects']['registry.cpp']['prior'] == patch['objects']['registry.cpp']['result']
    assert patch['consumer']['archive_windows'].endswith('/w/validated-libps2game.a')
    assert patch['archive_binding'] == receipt['build_cache']['libps2game.a']
    assert {p: p.read_bytes() for p in before} == before
    assert not (tmp_path / 'obj/delta/CMakeFiles/ps2game.dir/registry.cpp.obj').exists()
    assert module.validate_game_cache(destination, cache['runtime'], cache['elf'], Path(receipt['generated']),
                                      cache['compiler'], cache['compile'])['archive_binding'] == patch['archive_binding']


@pytest.mark.parametrize('members,message', [
    ([('../evil.cpp.obj', b'x'), ('unit.cpp.obj', b'y')], 'unsafe'),
    ([('unit.cpp.obj', b'x'), ('unit.cpp.obj', b'y')], 'duplicate'),
    ([('registry.cpp.obj', b'x')], 'source set/count'),
    ([('registry.cpp.obj', b'x'), ('unit.cpp.obj', b'y'), ('extra.cpp.obj', b'z')], 'source set/count'),
])
def test_patch_rejects_unsafe_or_unexpected_archive_before_compilation(game_cache, tmp_path, monkeypatch, members, message):
    prepare_patch_archive(game_cache, members)
    argv, events, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch, changed=True)
    argv += ['--game-cache-patch', str(game_cache['prior'])]
    with pytest.raises(ValueError, match=message):
        module.main()
    assert 'delta-build' not in events and 'build' not in events
    assert not destination.exists()


@pytest.mark.parametrize('failure,message', [
    ('delta', 'returned non-zero'), ('ar_bytes', 'object bytes mismatch'),
    ('ignored_import', 'did not consume PS2_GAME_LIB'), ('unlinked_import', 'did not consume PS2_GAME_LIB'),
    ('tamper_archive', 'changed during native compilation'), ('tamper_object', 'changed during native compilation'),
    ('tamper_header', 'changed during native compilation'), ('tamper_runtime', 'runtime source is modified'),
    ('missing_original', 'missing generated input'), ('missing_cache', 'missing/invalid input'),
])
def test_patch_failures_never_fall_back_or_publish(game_cache, tmp_path, monkeypatch, failure, message):
    cache = game_cache
    prepare_patch_archive(cache)
    def tamper(build, generated):
        paths = {'tamper_archive': build / 'validated-libps2game.a',
                 'tamper_object': tmp_path / 'obj/delta/CMakeFiles/ps2game.dir/unit.cpp.obj',
                 'tamper_header': cache['runtime'] / 'runtime/include/ps2/cpu.hpp',
                 'tamper_runtime': cache['runtime'] / 'source.cpp'}
        if failure in paths:
            path = paths[failure]
            path.write_bytes(path.read_bytes() + b'// racing edit\n')
    argv, events, destination, out = install_fake_windows_boundary(
        cache, tmp_path, monkeypatch, changed=True, ignore_import=failure == 'ignored_import',
        omit_link=failure == 'unlinked_import', fail_delta=failure == 'delta',
        ar_tamper=failure == 'ar_bytes', tamper_on_build=tamper)
    argv += ['--game-cache-patch', str(cache['prior'])]
    if failure == 'missing_original':
        # Keep producer available but make receipt's required original source missing.
        cache['receipt']['generated'] = str(tmp_path / 'missing-original')
        save_receipt(cache)
    if failure == 'missing_cache':
        (cache['prior'] / 'build-cache/libps2game.a').unlink()
    with pytest.raises((ValueError, RuntimeError, subprocess.CalledProcessError), match=message):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'
    assert not (tmp_path / 'obj/delta/libps2game.a').exists()


def test_cache_cli_modes_are_mutually_exclusive(monkeypatch):
    monkeypatch.setattr(sys, 'argv', ['build_windows.py', '--runtime', '.', '--translator', '.', '--elf', '.',
                                      '--generated', '.', '--destination', '.', '--game-cache', '.', '--game-cache-patch', '.'])
    with pytest.raises(SystemExit) as error:
        module.main()
    assert error.value.code == 2


def test_patch_admits_only_root_cpp_deltas_and_new_runtime_dependency(game_cache):
    cache = game_cache
    (cache['runtime'] / 'runtime/include/text.hpp').write_text('// new hook ABI\n')
    (cache['generated'] / 'unit.cpp').write_text('#include "units.hpp"\n#include "text.hpp"\nint game(){return 43;}\n')
    result = admit(cache, patch=True)
    assert result['rebuilt_units'] == ['unit.cpp']
    assert result['reused_units'] == ['registry.cpp']
    assert 'runtime/include/text.hpp' in result['inputs']['runtime_headers']
    with pytest.raises(ValueError, match='generated source/header'):
        admit(cache)


@pytest.mark.parametrize('drift,message', [
    ('old_source', 'recorded game input'), ('generated_header', 'shared generated'),
    ('source_set', 'source set'), ('runtime_header', 'original compile-time runtime header'),
    ('flags', 'compile flags'), ('legacy', 'retired path-only cache receipt'),
])
def test_patch_rejects_non_cpp_drift(game_cache, drift, message):
    cache = game_cache
    if drift == 'old_source':
        (cache['old'] / 'unit.cpp').write_text('// missing original bytes\n')
    elif drift == 'generated_header':
        (cache['generated'] / 'units.hpp').write_text('// changed shared ABI\n')
    elif drift == 'source_set':
        (cache['generated'] / 'extra.cpp').write_text('// added TU\n')
    elif drift == 'runtime_header':
        (cache['runtime'] / 'runtime/include/ps2/cpu.hpp').write_text('// changed ABI\n')
    elif drift == 'flags':
        cache['compile']['units']['unit.cpp'].append('-ffast-math')
    else:
        del cache['receipt']['compiler_sha256']
        save_receipt(cache)
    with pytest.raises(ValueError, match=message):
        admit(cache, patch=True)


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source'])
def test_widescreen_receipt_or_source_drift_prevents_publication(game_cache, tmp_path, monkeypatch, artifact):
    def tamper(build, generated):
        path = {'binding': generated / 'widescreen-hooks-binding.json',
                'receipt': generated / 'at1-widescreen-instrumentation.json',
                'raw_source': tmp_path / 'obj/fastboot-generated/unit.cpp'}[artifact]
        path.write_bytes(path.read_bytes() + b'\n')
    argv, _, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch, tamper_on_build=tamper)
    with pytest.raises(RuntimeError, match='widescreen transform inputs changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


def install_fastboot_api_fixture(cache, tmp_path, monkeypatch, *, refuse=False):
    """Temporary helper API boundary, NOT the sibling worker's fastboot semantics."""
    for folder in [cache['old'], cache['generated']]:
        (folder / 'unit_0013.cpp').write_text('#include "units.hpp"\n// original title unit\n')
    cache['compile']['units']['unit_0013.cpp'] = FIXTURE_FLAGS.copy()
    cache['receipt']['game_inputs'] = module.game_inputs(cache['old'], cache['runtime'])
    prepare_patch_archive(cache, [(p.name + '.obj', ('old:' + p.name).encode()) for p in cache['old'].glob('*.cpp')])
    script = tmp_path / 'instrument_fastboot_units.py'
    script.write_text('''from pathlib import Path
import hashlib, shutil
def instrument(source, destination, elf):
    source, destination, elf = map(Path, (source, destination, elf))
    assert not destination.exists(), 'helper requires fresh output'
    before = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir()}
    shutil.copytree(source, destination)
    with (destination / 'unit_0013.cpp').open('a') as stream:
        stream.write('// four fastboot hook sites (boundary fixture only)\\n')
    assert before == {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir()}
    return {'format':'fastboot-api-fixture', 'source':str(source), 'input_files':before,
            'elf_sha256':hashlib.sha256(elf.read_bytes()).hexdigest(), 'hook_count':4}
''')
    if refuse:
        script.write_text('def instrument(source, destination, elf):\n    raise ValueError("unsupported fastboot source")\n')
    original = module.hook_script
    monkeypatch.setattr(module, 'hook_script', lambda mode: script if mode == 'fastboot' else original(mode))
    return script


def portable_aot_source_roster():
    # Match the established tests/run_portable.generate_aot receipt contract.
    # An added producer dependency changes this set and fails reuse, rather than
    # silently accepting a receipt that only binds a subset of current files.
    runtime = ROOT/'upstream/runtime'
    paths = [*(runtime/'recomp'/name for name in
        ('main.cpp','r5900.cpp','elf.cpp','analysis.cpp','codegen.cpp','eerecomp_gen.cpp','snr2.cpp')),
        *(runtime/'recomp').glob('*.hpp'), *(runtime/'runtime/include').rglob('*.hpp'),
        ROOT/'tools/build_windows.py', ROOT/module.UI_PROFILE_SOURCE,
        ROOT/'tools/instrument_resource_units.py', ROOT/'tools/instrument_fastboot_units.py',
        *(ROOT/name for name in module.resource_profile(ROOT).adapter_sources(ROOT))]
    return {str(path.relative_to(ROOT)) for path in paths}


def test_battle_aot_args_only_enable_the_exact_retail_executable():
    retail = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    assert module.retail_aot_args(retail) == ('--indexed-jump-table', '26c3c8')
    assert module.retail_aot_args(retail[:-1] + '0') == ()


def fresh_raw_generated(private):
    """One owned fresh translator output replaces the deleted historical AOT tree."""
    if os.environ.get('AT1_AOT_RECEIPT'):
        receipt_path = Path(os.environ['AT1_AOT_RECEIPT'])
        receipt = json.loads(receipt_path.read_text())
        translator = receipt_path.parent/'eerecomp'
        assert translator.is_file() and module.digest(translator) == receipt['eerecomp_sha256']
        elf = Path(os.environ['AT1_ELF'])
        generated = Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
        assert receipt['status'] == 'passed'
        assert module.digest(elf) == receipt['elf_sha256']
        assert set(receipt['sources']) == portable_aot_source_roster()
        assert receipt['sources'] and all(module.digest(ROOT/name) == value
                                          for name,value in receipt['sources'].items())
        assert {p.name: module.digest(p) for p in generated.iterdir() if p.is_file()} == receipt['generated_sha256']
        seeds = module.bootstrap_entries(elf)
        assert {name: hex(value) for name,value in seeds.items()} == receipt['bootstrap_entries']
        entries = generated/'bootstrap-entries.txt'
        assert entries.read_text() == ''.join(f'{value:x}\n' for value in seeds.values())
        assert module.digest(entries) == receipt['bootstrap_entries_file']['sha256']
        return generated
    from run_portable import generate_aot
    target = Path(os.environ['AGENT_OBJ_DIR']).parent / 'shared-raw-fixture'
    receipt_path = target/'receipt.json'
    compiler = shutil.which(os.environ.get('CXX') or 'clang++') or shutil.which('g++')
    assert compiler, 'host C++20 compiler unavailable for production-seeded AOT fixture'
    elf = private/'retail-files/SLPS_256.04'
    receipt = json.loads(receipt_path.read_text()) if receipt_path.is_file() else generate_aot(target, compiler, elf)
    assert receipt['status'] == 'passed', receipt.get('error')
    assert module.digest(elf) == receipt['elf_sha256']
    assert set(receipt['sources']) == portable_aot_source_roster()
    assert all(module.digest(ROOT/name) == value for name,value in receipt['sources'].items())
    generated = target/'generated-raw'
    assert {p.name:module.digest(p) for p in generated.iterdir() if p.is_file()} == receipt['generated_sha256']
    return generated


def install_actual_pointer_fixture(cache, *, desktop=False, raw=False, recipe=False, ru=False):
    private = Path(__import__('os').environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
    if raw and os.environ.get('AT1_AOT_RECEIPT'):
        # Reuse authenticated output; this branch does not rerun translation.
        elf = Path(os.environ['AT1_ELF'])
        generated = fresh_raw_generated(private)
        module.ui_profile_validator().load_profile().validate(elf.read_bytes())
    else:
        elf = private / 'retail-files/SLPS_256.04'
        generated = private / 'generated/retail-2f0a3fe2-text-ascii'
        if not elf.is_file() or not generated.is_dir():
            pytest.skip('private exact-retail ELF/AOT unavailable')
        # Actual pinned complete units, not arbitrary caller-authored hook snippets.
        if raw:
            generated = fresh_raw_generated(private)
    names = ['unit_0007.cpp', 'unit_0022.cpp', 'unit_0023.cpp', 'unit_0025.cpp', 'unit_006F.cpp']
    if desktop:
        names += ['unit_0001.cpp', 'unit_0006.cpp', 'unit_000F.cpp', 'unit_0010.cpp', 'unit_0005.cpp', 'unit_0008.cpp', 'unit_000C.cpp',
                  'unit_0013.cpp', 'unit_0028.cpp', 'unit_0090.cpp', 'unit_0074.cpp', 'unit_0073.cpp']
    if desktop:
        # Current builder always composes the keyboard adapter after desktop.
        tree = ast.parse((ROOT/'tools/instrument_menu_keyboard_units.py').read_text())
        roster = next(ast.literal_eval(n.value) for n in tree.body
                      if isinstance(n, ast.Assign) and any(isinstance(t, ast.Name)
                      and t.id == 'UNIT_SHA256' for t in n.targets))
        names = sorted(set(names) | set(roster))
    if desktop:
        tree = ast.parse((ROOT/'tools/instrument_widescreen_units.py').read_text())
        roster = next(ast.literal_eval(n.value) for n in tree.body
                      if isinstance(n, ast.Assign) and any(isinstance(t, ast.Name)
                      and t.id == 'COMPOSITION_UNITS' for t in n.targets))
        names = sorted(set(names) | set(roster))
    if recipe:
        tree = ast.parse((ROOT/'tools/instrument_recipe_pointer_units.py').read_text())
        for node in tree.body:
            if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and
                    t.id in {'UNIT_SHA256', 'TARGET_UNIT_SHA256'} for t in node.targets):
                names = sorted(set(names) | set(ast.literal_eval(node.value)))
    for name in names:
        shutil.copy2(generated / name, cache['old'] / name)
    extras = ({'native/'+n: module.native_profile_sources()['native/'+n] for n in
               ['at1_fastboot.hpp', 'at1_widescreen.hpp']} if desktop else {})
    if desktop:
        extras.update(module.BATTLE_NATIVE_SOURCES)
        extras['upstream/runtime/runtime/include/at1_encounter_gauge.hpp'] = 'runtime/include/at1_encounter_gauge.hpp'
    cmake = cache['runtime'] / 'CMakeLists.txt'
    cmake.write_text((cmake.read_text() if cmake.exists() else '') +
                     '\ntarget_include_directories(ps2runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include" "${AT1_NATIVE_SOURCE_DIR}")\n')
    for public, staged in {**(module.DESKTOP_NATIVE_SOURCES if desktop else module.POINTER_NATIVE_SOURCES), **extras}.items():
        if public == staged:
            cmake = cache['runtime'] / 'CMakeLists.txt'
            cmake.write_text((cmake.read_text() if cmake.exists() else '') + '\n' + module._NATIVE_SOURCES.direct_cmake_source(public) + '\n')
            continue
        path = cache['runtime'] / staged
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, path)
    if recipe:
        for name in ('runtime/src/kernel.cpp', 'runtime/include/ps2/recipe_pointer_setter.hpp', 'runtime/include/ps2/items_target_setter.hpp'):
            path = cache['runtime'] / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('// synthetic native execution boundary; CPU execution is tested separately\n')
    if ru:
        stage_ru_sources(cache['runtime'])
        # Current text-layout helper reaches real PS2 memory/MMI headers.
        # Keep explicit synthetic boundaries already installed by game_cache;
        # supply missing dependencies from the authenticated runtime snapshot.
        origin = ROOT/'upstream/runtime/runtime/include'
        for name in ('ps2/memory.hpp', 'ps2/mmi.hpp', 'ps2/scratch_revision.hpp',
                     'scene_registry_revision.hpp', 'source_memory_revision.hpp'):
            source = origin/name
            target = cache['runtime']/'runtime/include'/name
            if not target.exists():
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
    if desktop or ru:
        stage_system_sources(cache['runtime'])
    subprocess.run(['git', '-C', str(cache['runtime']), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(cache['runtime']), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'actual pointer ABI fixture'], check=True)
    source = module.source_identity(cache['runtime'], None)
    cache['elf'] = elf
    cache['compile']['units'] = {p.name: FIXTURE_FLAGS.copy() for p in cache['old'].glob('*.cpp')}
    cache['receipt'].update({'runtime_revision': source['revision'], 'runtime_source': source,
        'elf_sha256': module.digest(elf), 'bootstrap_entries': {k: hex(v) for k, v in module.bootstrap_entries(elf).items()},
        'game_compile': cache['compile'], 'game_inputs': module.game_inputs(cache['old'], cache['runtime'])})
    prepare_patch_archive(cache, [(p.name+'.obj', ('old:'+p.name).encode()) for p in cache['old'].glob('*.cpp')])


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source', 'direct_header', 'direct_system', 'direct_ui_source', 'direct_prompt_source'])
def test_ui_bound_artifact_drift_never_publishes(game_cache, tmp_path, monkeypatch, artifact):
    cache = game_cache
    stage_ru_sources(cache['runtime'])
    stage_system_sources(cache['runtime'])
    bind_fixture_runtime(cache)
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
def test_ui_instrumenter_module_source_claim_must_match_staged_canonical_sources(game_cache, tmp_path, monkeypatch, mode, source, change):
    cache = game_cache
    stage_ru_sources(cache['runtime'])
    stage_system_sources(cache['runtime'])
    if mode == 'name_text':
        stage_name_sources(cache['runtime'])
    bind_fixture_runtime(cache)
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
def test_pointer_accepts_only_exact_new_choice_text_guard_body(game_cache, monkeypatch, drift):
    install_actual_pointer_fixture(game_cache, raw=True)
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    import instrument_pointer_units as pointer
    files = {p.name: p.read_bytes() for p in game_cache['old'].iterdir()}
    name = 'unit_0022.cpp'
    anchor = b'L_0018BDD0:\n'
    guard = b'    if (ps2::at1_text::observe(c, 0x0018BDD0u)) return;\n'
    files[name] = b'#include "at1_text_overlay.hpp"\n'+files[name].replace(anchor, anchor+guard, 1)
    assert pointer.sha(files[name]) in pointer.UNIT_SHA256[name]
    assert '0018BDD0' in pointer.sites(files)
    if drift == 'wrong_guard':
        files[name] = files[name].replace(guard, guard.replace(b'0018BDD0', b'0018BDD4'), 1)
    else:
        files[name] += b'// unreviewed whole-unit change\n'
    with pytest.raises(ValueError, match='first instruction drift|unit SHA-256 drift'):
        pointer.sites(files)


@pytest.mark.parametrize('drift', ['missing', 'modified'])
def test_patch_still_checks_old_header_after_changed_roots_drop_that_include(game_cache, drift):
    cache = game_cache
    header = cache['runtime']/'runtime/include/legacy_text.hpp'
    header.write_text('// old compile-time hook ABI, no longer included by changed roots\n')
    bind_fixture_runtime(cache)
    with (cache['old']/'unit.cpp').open('a') as stream:
        stream.write('#include "legacy_text.hpp"\n')
    cache['receipt']['game_inputs'] = module.game_inputs(cache['old'], cache['runtime'])
    save_receipt(cache)
    assert admit(cache, patch=True)['rebuilt_units'] == ['unit.cpp']
    assert 'runtime/include/legacy_text.hpp' not in module.game_inputs(cache['generated'], cache['runtime'])['runtime_headers']
    if drift == 'missing':
        header.unlink()
    else:
        header.write_text('// changed old ABI\n')
    with pytest.raises(ValueError, match='missing quoted header|original compile-time runtime header'):
        admit(cache, patch=True)


def test_native_name_sources_require_the_complete_canonical_pair(fixture_repo):
    expected = stage_ru_sources(fixture_repo)
    assert module.validate_native_sources(fixture_repo) == expected
    with pytest.raises(ValueError, match='source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo, name_text_hooks=True)
    expected.update(stage_name_sources(fixture_repo))
    assert len(module.NAME_NATIVE_SOURCES) == 2
    assert module.validate_native_sources(fixture_repo) == expected
    assert module.validate_native_sources(fixture_repo, name_text_hooks=True) == expected


@pytest.mark.parametrize('failure', [False, True])
def test_native_build_owns_shared_sdk_lock_and_releases_on_exit(game_cache, tmp_path, monkeypatch, failure):
    import fcntl
    install_fake_windows_boundary(game_cache, tmp_path, monkeypatch)
    output = module.subprocess.check_output
    lock_path = game_cache['sdk'] / '.at1-windows-build.lock'
    observed = []
    def while_native(command, **kwargs):
        if command == [str(game_cache['compiler']), '-dumpmachine']:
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
def test_build_race_preserves_the_other_build_receipt(game_cache, tmp_path, monkeypatch, published_while_waiting):
    import fcntl

    _, _, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch)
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
        if command == [str(game_cache['compiler']), '-dumpmachine']:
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


@pytest.mark.parametrize('public', module.NAME_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_staged_name_mirror_is_required_even_without_flag(fixture_repo, public, drift):
    stage_ru_sources(fixture_repo)
    stage_name_sources(fixture_repo)
    staged = module.NAME_NATIVE_SOURCES[public]
    if public == staged:
        if drift == 'missing':
            cmake = fixture_repo / 'CMakeLists.txt'
            cmake.write_text(cmake.read_text().replace(module._NATIVE_SOURCES.direct_cmake_source(public), ''))
            error = 'native source absent from runtime CMake consumer'
        else:
            retired = fixture_repo / module._NATIVE_SOURCES.native_mirrors(Path(public).name)[public]
            retired.parent.mkdir(parents=True, exist_ok=True)
            if drift == 'bytes':
                retired.write_bytes((ROOT / public).read_bytes() + b'// stale name module\n')
            else:
                retired.symlink_to(ROOT / public)
            error = 'retired native runtime mirror'
    else:
        path = fixture_repo / staged
        if drift == 'bytes':
            path.write_bytes(path.read_bytes()+b'// stale name module\n')
        else:
            path.unlink()
            if drift == 'symlink':
                path.symlink_to(ROOT / public)
        error = 'canonical native/runtime source'
    with pytest.raises(ValueError, match=error):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('mutation', [None, 'status', 'elf', 'translator', 'source', 'missing-source', 'output', 'bootstrap'])
def test_portable_raw_reuse_rejects_identity_drift(tmp_path, monkeypatch, mutation):
    # Invented tiny bytes exercise the reuse verifier, not retail translation.
    raw=tmp_path/'generated-raw';raw.mkdir()
    elf=tmp_path/'boot.elf';elf.write_bytes(b'invented ELF boundary')
    translator=tmp_path/'eerecomp';translator.write_bytes(b'invented translator boundary')
    (raw/'unit.cpp').write_bytes(b'invented output')
    entries=raw/'bootstrap-entries.txt';entries.write_text('1234\n')
    receipt={'status':'passed','elf_sha256':module.digest(elf),
             'eerecomp_sha256':module.digest(translator),
             'sources':{name:module.digest(ROOT/name) for name in portable_aot_source_roster()},
             'generated_sha256':{p.name:module.digest(p) for p in raw.iterdir()},
             'bootstrap_entries':{'.init':'0x1234'},
             'bootstrap_entries_file':{'sha256':module.digest(entries)}}
    if mutation=='status':receipt['status']='failed'
    elif mutation=='elf':elf.write_bytes(b'drift')
    elif mutation=='translator':translator.write_bytes(b'drift')
    elif mutation=='source':receipt['sources']['tools/build_windows.py']='0'*64
    elif mutation=='missing-source':receipt['sources'].pop('tools/build_windows.py')
    elif mutation=='output':(raw/'unit.cpp').write_bytes(b'drift')
    elif mutation=='bootstrap':receipt['bootstrap_entries']['.init']='0x1238'
    path=tmp_path/'receipt.json';path.write_text(json.dumps(receipt))
    monkeypatch.setenv('AT1_AOT_RECEIPT',str(path))
    monkeypatch.setenv('AT1_ELF',str(elf))
    monkeypatch.setenv('AT1_SYSTEM_MENU_GENERATED',str(raw))
    monkeypatch.setattr(module,'bootstrap_entries',lambda _: {'.init':0x1234})
    if mutation is None:assert fresh_raw_generated(tmp_path/'unavailable-history')==raw
    else:
        with pytest.raises(AssertionError):fresh_raw_generated(tmp_path/'unavailable-history')


def test_only_current_battle_flush_receipts_are_accepted():
    hooks = {pc: 'unit_0001.cpp' for pc in
             ('001069D0', '001068C0', '00106A90', '00106320', '00106A4C', '00106BAC')}
    hooks.update({'00118B58': 'unit_0006.cpp', '00116690': 'unit_0005.cpp', '00114A04': 'unit_0005.cpp'})
    current = {'format': 'at1-texture-label-unit-output-v2',
               'hooks': {**hooks, '00106BF4': 'unit_0001.cpp'}}
    assert module.valid_texture_label_hooks(current)
    # The new empty-QWC source frontiers are mandatory too. Reject the prior
    # eight-hook receipt, an omitted owner, a wrong unit and any extra hook;
    # matching only a subset would hide drift in a freshly generated build.
    legacy = {pc: unit for pc, unit in current['hooks'].items()
              if pc not in ('00106A4C', '00106BAC')}
    assert not module.valid_texture_label_hooks({**current, 'hooks': legacy})
    for pc in current['hooks']:
        missing = dict(current['hooks']); del missing[pc]
        assert not module.valid_texture_label_hooks({**current, 'hooks': missing})
        wrong_unit = {**current['hooks'], pc: 'unit_FFFF.cpp'}
        assert not module.valid_texture_label_hooks({**current, 'hooks': wrong_unit})
    assert not module.valid_texture_label_hooks({**current,
        'hooks': {**current['hooks'], '00106B6C': 'unit_0001.cpp'}})
    for fmt, flush in [('at1-texture-label-unit-output-v1', '00106B6C'),
                       ('at1-texture-label-unit-output-v2', '00106B6C'),
                       ('unknown', '00106BF4')]:
        assert not module.valid_texture_label_hooks({'format': fmt, 'hooks': {**hooks, flush: 'unit_0001.cpp'}})
