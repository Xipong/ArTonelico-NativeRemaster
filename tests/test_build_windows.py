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
    changed = ['source.cpp']
    diff = subprocess.check_output(['git', '-C', str(repo), 'diff', '--binary', 'HEAD'])
    binding = {'base_revision': subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip(),
               'diff_sha256': hashlib.sha256(diff).hexdigest(),
               'files': {name: module.digest(repo / name) for name in changed}, 'patches': []}
    path.write_text(json.dumps(binding))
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
                       'units': {name: module.LEGACY_FLAGS.copy() for name in ['registry.cpp', 'unit.cpp']}}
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
    for public, staged in sources.items():
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    support = module.host_support_sources(runtime)
    for public, staged in support.items():
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    return {public: module.digest(ROOT / public) for public in sources | support}


def stage_name_sources(runtime):
    for public, staged in module.NAME_NATIVE_SOURCES.items():
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    return {public: module.digest(ROOT / public) for public in module.NAME_NATIVE_SOURCES}


def stage_system_sources(runtime):
    for public, staged in module.SYSTEM_NATIVE_SOURCES.items():
        target = runtime / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
    cmake = runtime / 'CMakeLists.txt'
    cmake.write_text((cmake.read_text() if cmake.exists() else '') + '\nadd_library(system runtime/src/at1_system_menu.cpp)\n')
    return {public: module.digest(ROOT / public) for public in module.SYSTEM_NATIVE_SOURCES}


def bind_fixture_runtime(cache):
    subprocess.run(['git', '-C', str(cache['runtime']), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(cache['runtime']), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'bound native fixture'], check=True)
    source = module.source_identity(cache['runtime'], None)
    cache['receipt'].update({'runtime_revision': source['revision'], 'runtime_source': source})
    save_receipt(cache)


def test_ru_sources_optional_for_legacy_runtime_but_required_for_ui(fixture_repo):
    assert module.validate_native_sources(fixture_repo) == {}
    with pytest.raises(ValueError, match='source missing'):
        module.validate_native_sources(fixture_repo, ui_text_hooks=True)
    expected = stage_ru_sources(fixture_repo)
    assert len(module.RU_NATIVE_SOURCES) == 11
    assert module.validate_native_sources(fixture_repo) == expected
    with pytest.raises(ValueError, match='at1_system_menu'):
        module.validate_native_sources(fixture_repo, ui_text_hooks=True)
    expected.update(stage_system_sources(fixture_repo))
    assert module.validate_native_sources(fixture_repo, ui_text_hooks=True) == expected


def test_system_native_sources_do_not_require_russian_text_modules(fixture_repo):
    expected = stage_system_sources(fixture_repo)
    assert module.SYSTEM_NATIVE_SOURCES == {
        'native/at1_system_menu.hpp': 'runtime/include/at1_system_menu.hpp',
        'native/at1_system_menu.cpp': 'runtime/src/at1_system_menu.cpp',
        'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp',
        'native/at1_native_ui_bridge.hpp': 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp',
        'native/at1_pc_settings_model.hpp': 'runtime/include/at1_pc_settings_model.hpp',
    }
    assert not (module.SYSTEM_NATIVE_SOURCES.keys() & module.RU_NATIVE_SOURCES.keys())
    assert module.validate_native_sources(fixture_repo) == expected


@pytest.mark.parametrize('missing', [False, True])
def test_system_native_sources_require_the_runtime_cmake_consumer(fixture_repo, missing):
    stage_system_sources(fixture_repo)
    cmake = fixture_repo / 'CMakeLists.txt'
    if missing:
        cmake.unlink()
    else:
        cmake.write_text('# complete pair exists but is not compiled\n')
    with pytest.raises(ValueError, match='native System source absent from runtime CMake consumer'):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('with_ru', [False, True])
def test_system_cmake_reference_requires_both_absent_modules_even_in_clean_runtime(fixture_repo, with_ru):
    stage_system_sources(fixture_repo)
    if with_ru:
        stage_ru_sources(fixture_repo)
    for staged in module.SYSTEM_NATIVE_SOURCES.values():
        (fixture_repo / staged).unlink()
    subprocess.run(['git', '-C', str(fixture_repo), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(fixture_repo), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'unresolved System consumer'], check=True)
    assert module.source_identity(fixture_repo, None)
    with pytest.raises(ValueError, match='source missing or symlink: .*at1_system_menu'):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('public', module.SYSTEM_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_staged_system_mirror_is_required_without_ui_or_ru(fixture_repo, public, drift):
    stage_system_sources(fixture_repo)
    path = fixture_repo / module.SYSTEM_NATIVE_SOURCES[public]
    if drift == 'bytes':
        path.write_bytes(path.read_bytes() + b'// stale System module\n')
    else:
        path.unlink()
        if drift == 'symlink':
            path.symlink_to(ROOT / public)
    with pytest.raises(ValueError, match='canonical native/runtime source'):
        module.validate_native_sources(fixture_repo)


@pytest.mark.parametrize('public', module.RU_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_ru_mirror_is_required_and_canonical_even_without_ui_flag(fixture_repo, public, drift):
    stage_ru_sources(fixture_repo)
    path = fixture_repo / module.RU_NATIVE_SOURCES[public]
    if drift == 'bytes':
        path.write_bytes(path.read_bytes() + b'// stale staged source\n')
    else:
        path.unlink()
        if drift == 'symlink':
            path.symlink_to(ROOT / public)
    with pytest.raises(ValueError, match='canonical native/runtime source'):
        module.validate_native_sources(fixture_repo)


def test_partial_ru_runtime_and_stale_core_cannot_bypass_mirror_contract(fixture_repo):
    path = fixture_repo / module.RU_NATIVE_SOURCES['native/at1_text_heap.hpp']
    path.parent.mkdir(parents=True)
    shutil.copy2(ROOT / 'native/at1_text_heap.hpp', path)
    with pytest.raises(ValueError, match='source missing'):
        module.validate_native_sources(fixture_repo)
    stage_ru_sources(fixture_repo)
    core = fixture_repo / module.TEXT_NATIVE_SOURCES['native/at1_text_overlay.cpp']
    core.write_bytes(core.read_bytes() + b'// stale delegated UI metric adapter\n')
    with pytest.raises(ValueError, match='source mismatch'):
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


def test_legacy_is_explicitly_pinned_and_carries_weaker_origin_provenance(game_cache, monkeypatch):
    cache = game_cache
    del cache['receipt']['compiler_sha256']
    del cache['receipt']['game_inputs']
    del cache['receipt']['game_compile']
    save_receipt(cache)
    with pytest.raises(ValueError, match='only the pinned known-fresh legacy'):
        admit(cache)
    monkeypatch.setattr(module, 'KNOWN_FRESH_LEGACY_RECEIPT', module.digest(cache['prior'] / 'build-receipt.json'))
    monkeypatch.setattr(module, 'KNOWN_FRESH_LEGACY_COMPILER', module.digest(cache['compiler']))
    result = admit(cache)
    assert 'no original compiler digest' in result['provenance']['origin']['compiler_binding']
    assert result['provenance']['origin']['generated_binding'] == 'known-fresh-legacy-files'
    assert result['provenance']['origin']['compile_binding'] == 'known-fresh-legacy-recipe'
    # A later modern receipt must retain the root legacy origin, not relabel it.
    cache['receipt']['compiler_sha256'] = module.digest(cache['compiler'])
    cache['receipt']['game_inputs'] = result['inputs']
    cache['receipt']['game_compile'] = cache['compile']
    cache['receipt']['game_cache'] = result['provenance']
    save_receipt(cache)
    assert admit(cache)['provenance']['origin'] == result['provenance']['origin']


@pytest.mark.parametrize('change', ['compiler', 'flags', 'generated', 'header'])
def test_known_legacy_rejects_later_drift(game_cache, monkeypatch, change):
    cache = game_cache
    del cache['receipt']['compiler_sha256']
    save_receipt(cache)
    monkeypatch.setattr(module, 'KNOWN_FRESH_LEGACY_RECEIPT', module.digest(cache['prior'] / 'build-receipt.json'))
    monkeypatch.setattr(module, 'KNOWN_FRESH_LEGACY_COMPILER', module.digest(cache['compiler']))
    if change == 'compiler':
        cache['compiler'].write_bytes(b'tampered compiler at same path')
    elif change == 'flags':
        cache['compile']['units']['unit.cpp'].append('-ffast-math')
    elif change == 'generated':
        (cache['generated'] / 'extra.cpp').write_text('// extra TU\n')
    else:
        (cache['runtime'] / 'runtime/include/ps2/detail/abi.hpp').write_text('// changed ABI\n')
    with pytest.raises(ValueError, match='drift'):
        admit(cache)


@pytest.mark.parametrize('directive,message', [
    ('#include "missing.hpp"\n', 'missing quoted header'),
    ('#define HEADER "ps2/generated.hpp"\n#include HEADER\n', 'unbound macro include'),
    ('#include "../../outside.hpp"\n', 'missing quoted header'),
])
def test_unresolved_include_dependencies_fail_closed(game_cache, directive, message):
    (game_cache['generated'] / 'extra.hpp').write_text(directive)
    with pytest.raises(ValueError, match=message):
        module.game_inputs(game_cache['generated'], game_cache['runtime'])


def write_compile_database(build, generated, include, compiler, flags=None, imported=False, archive=''):
    entries = []
    if not imported:
        for source in sorted(generated.glob('*.cpp')):
            actual_flags = [item.replace('$GENERATED', str(generated)).replace('$RUNTIME_INCLUDE', str(include))
                            for item in (flags or module.LEGACY_FLAGS)]
            entries.append({'file': str(source), 'directory': str(build),
                            'command': ' '.join([str(compiler), *actual_flags,
                                                 '-o', f'CMakeFiles/ps2game.dir/{source.name}.obj', '-c', str(source)])})
    (build / 'compile_commands.json').write_text(json.dumps(entries))
    (build / 'CMakeCache.txt').write_text('PS2_GAME_LIB:FILEPATH=' + archive + '\n')
    edges = [f'build CMakeFiles/ps2game.dir/{p.name}.obj: CXX_COMPILER__ps2game_Release {p}\n'
             for p in sorted(generated.glob('*.cpp'))] if not imported else []
    edges.append(f'build ps2run.exe: CXX_EXECUTABLE_LINKER__ps2run_Release main.obj | {archive}\n'
                 f'  LINK_LIBRARIES = {archive}\n\n')
    (build / 'build.ninja').write_text(''.join(edges))


def test_actual_cmake_compile_commands_bind_per_unit_flags_and_target(game_cache, tmp_path):
    cache = game_cache
    write_compile_database(tmp_path, cache['generated'], cache['runtime'] / 'runtime/include', cache['compiler'])
    actual = module.game_compile_commands(tmp_path, str(cache['generated']), str(cache['runtime'] / 'runtime/include'),
                                          str(cache['compiler']), module.WINDOWS_TARGET)
    assert actual == cache['compile']


def install_fake_windows_boundary(cache, tmp_path, monkeypatch, *, ignore_import=False, tamper_on_build=None,
                                  changed=False, fail_delta=False, omit_link=False, ar_tamper=False,
                                  real_transforms=False, translation_source=None):
    """Mock only OS execution; run main's real producer/admission/copy/receipt path."""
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
                'instrument_text_units.py', 'instrument_widescreen_units.py',
                'instrument_ui_text_units.py', 'instrument_name_text_units.py',
                'instrument_resource_units.py', 'instrument_audio_units.py', 'instrument_texture_label_units.py']:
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
                with (target / 'unit.cpp').open('a') as stream:
                    stream.write('// ' + mode + ' transformed root unit\n')
                result_name = {'ui_text': 'at1-ui-instrumentation.json',
                               'name_text': 'at1-name-instrumentation.json'}.get(mode, 'at1-'+mode+'-instrumentation.json')
                result = {'fixture_receipt': True}
                if mode in ('ui_text', 'name_text'):
                    owners = ('at1_ui_text','at1_input_prompts','at1_system_menu') if mode == 'ui_text' else ('at1_name_text',)
                    result['module_sources'] = {'native/'+owner+ext: module.digest(ROOT/('native/'+owner+ext))
                                                for owner in owners for ext in ('.hpp','.cpp')}
                    if mode == 'ui_text':
                        for name in ('at1_native_ui.hpp', 'at1_text_layout.hpp', 'at1_pc_settings_model.hpp'):
                            public = 'native/' + name
                            result['module_sources'][public] = module.digest(ROOT / public)
                        result['source_profile'] = module.ui_source_profile(ROOT)
                        result['input'] = {'profile_id': result['source_profile']['id'],
                                           'profile_sha256': result['source_profile']['sha256']}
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
                write_compile_database(cwd, new, cache['runtime'] / 'runtime/include', cache['compiler'],
                                       imported=importing and not ignore_import, archive=archive)
                if omit_link and importing:
                    (cwd / 'build.ninja').write_text('build ps2run.exe: CXX_EXECUTABLE_LINKER__Release main.obj\n\n')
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

    monkeypatch.setattr(module.subprocess, 'check_output', output)
    monkeypatch.setattr(module.subprocess, 'run', run)
    argv = ['build_windows.py', '--runtime', str(cache['runtime']), '--translator', str(translator),
            '--elf', str(cache['elf']), '--generated', str(new), '--destination', str(destination),
            '--sdk-root', str(sdk)]
    monkeypatch.setattr(sys, 'argv', argv)
    return argv, events, destination, out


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
    assert receipt['compiler_sha256'] == module.digest(cache['compiler'])
    assert receipt['compiler_target'] == module.WINDOWS_TARGET
    assert receipt['game_compile'] == cache['compile']
    assert '-DCMAKE_OBJECT_PATH_MAX=160' in receipt['mapped_configure']
    assert receipt['game_inputs'] == cache['receipt']['game_inputs']
    assert events == ['translate', 'configure-full', *(['configure-import'] if reuse else []),
                      'configure-import' if reuse else 'configure-full', 'build']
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


def test_real_cmake_import_consumes_game_archive_without_compiling_generated_units(game_cache, tmp_path):
    """Small host-only producer → imported CMake consumer; no Windows/game build."""
    cmake, compiler = shutil.which('cmake'), shutil.which('clang++') or shutil.which('g++')
    assert cmake and compiler and shutil.which('make'), 'focused integration needs CMake, a host C++20 compiler and make'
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
    assert all(set(flags) == set(module.LEGACY_FLAGS) for flags in contract['units'].values())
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
    (template / 'registry.cpp').write_text('#include "units.hpp"\nint stable() { return 7; }\n')
    (runtime / 'source.cpp').write_text('int runtime_value() { return 7; }\n')
    (runtime / 'main.cpp').write_text(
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
add_executable(ps2run main.cpp)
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
                '--destination', str(root / 'published'), '--sdk-root', str(sdk), '--jobs', '2']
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


@pytest.mark.parametrize('changed,hooks', [(False, False), (True, False), (False, True)])
def test_main_patches_exact_changed_objects_and_binds_consumer(game_cache, tmp_path, monkeypatch, changed, hooks):
    cache = game_cache
    prepare_patch_archive(cache)
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch, changed=changed)
    argv += ['--game-cache-patch', str(cache['prior'])]
    if hooks:
        argv += ['--text-hooks']
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    patch = receipt['game_cache']
    assert patch['mode'] == 'patched'
    assert patch['rebuilt_units'] == (['unit.cpp'] if changed or hooks else [])
    assert patch['reused_units'] == (['registry.cpp'] if changed or hooks else ['registry.cpp', 'unit.cpp'])
    assert ('delta-build' in events) == bool(changed or hooks)
    assert ('archive-patch' in events) == bool(changed or hooks)
    assert patch['objects']['registry.cpp']['prior'] == patch['objects']['registry.cpp']['result']
    assert patch['consumer']['archive_windows'].endswith('/w/validated-libps2game.a')
    assert patch['archive_binding'] == receipt['build_cache']['libps2game.a']
    assert {p: p.read_bytes() for p in before} == before
    assert not (tmp_path / 'obj/delta/CMakeFiles/ps2game.dir/registry.cpp.obj').exists()
    if hooks:
        assert events[:3] == ['translate', 'text-snapshot', 'text-apply']
        raw = tmp_path / 'obj/raw-generated'
        final = Path(receipt['generated'])
        assert (raw / 'unit.cpp').read_bytes() == (cache['old'] / 'unit.cpp').read_bytes()
        assert (final / 'unit.cpp').read_bytes() != (raw / 'unit.cpp').read_bytes()
        assert receipt['text_hooks']['binding']['sha256'] == module.digest(final / 'text-hooks-binding.json')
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
    ('flags', 'compile flags'), ('legacy', 'partial cache requires'),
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


@pytest.mark.parametrize('text', [False, True])
def test_main_widescreen_flag_composes_fresh_stages_and_partial_cache(game_cache, tmp_path, monkeypatch, text):
    cache = game_cache
    prepare_patch_archive(cache)
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, _ = install_fake_windows_boundary(cache, tmp_path, monkeypatch)
    argv += ['--widescreen-hooks', '--game-cache-patch', str(cache['prior'])]
    if text:
        argv += ['--text-hooks']
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    assert events[:5 if text else 3] == ['translate', *(['text-snapshot', 'text-apply'] if text else []),
                                         'widescreen-snapshot', 'widescreen-apply']
    assert receipt['game_cache']['rebuilt_units'] == ['unit.cpp']
    assert receipt['game_cache']['reused_units'] == ['registry.cpp']
    assert receipt['game_cache']['objects']['registry.cpp']['prior'] == receipt['game_cache']['objects']['registry.cpp']['result']
    raw = tmp_path / 'obj/raw-generated'
    assert (raw / 'unit.cpp').read_bytes() == (cache['old'] / 'unit.cpp').read_bytes()
    final = Path(receipt['generated'])
    for mode in ['widescreen', *(['text'] if text else [])]:
        hook = receipt[mode + '_hooks']
        for field in ['binding', 'receipt', 'script', 'interpreter']:
            assert hook[field]['sha256'] == module.digest(Path(hook[field]['path']))
    if text:
        stage = tmp_path / 'obj/text-generated'
        assert Path(receipt['widescreen_hooks']['raw_generated']) == stage
        assert not (stage / 'text-hooks-binding.json').exists()  # never mutate an input stage
        assert (final / 'unit.cpp').read_text().count('transformed root unit') == 2
    assert {p: p.read_bytes() for p in before} == before
    assert admit({**cache, 'prior': destination, 'generated': final})['archive_binding'] == receipt['build_cache']['libps2game.a']


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source'])
def test_widescreen_receipt_or_source_drift_prevents_publication(game_cache, tmp_path, monkeypatch, artifact):
    def tamper(build, generated):
        path = {'binding': generated / 'widescreen-hooks-binding.json',
                'receipt': generated / 'at1-widescreen-instrumentation.json',
                'raw_source': tmp_path / 'obj/raw-generated/unit.cpp'}[artifact]
        path.write_bytes(path.read_bytes() + b'\n')
    argv, _, destination, out = install_fake_windows_boundary(game_cache, tmp_path, monkeypatch, tamper_on_build=tamper)
    argv += ['--widescreen-hooks']
    with pytest.raises(RuntimeError, match='widescreen transform inputs changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('text', [False, True, 'prior-text-cache', 'prior-legacy-text-cache'])
def test_real_hook_clis_to_builder_partial_cache_no_game_compilation(game_cache, tmp_path, monkeypatch, text):
    """Real snapshot/apply CLIs + exact retail ELF; mock only native OS/build boundary."""
    private = Path(__import__('os').environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
    elf = private / 'retail-files/SLPS_256.04'
    if not elf.is_file():
        pytest.skip('private exact-retail ELF is not available')
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_widescreen_units as wide
    import instrument_text_units as txt
    cache, old = game_cache, game_cache['old']
    # Projection statement witnesses plus exact pinned UI-composition units.
    generated = private / 'generated/retail-2f0a3fe2-text-ascii'
    if text:
        generated = fresh_raw_generated(private)
    for name in {*wide.COMPOSITION_UNITS, 'unit_000F.cpp', 'unit_0010.cpp', 'unit_0022.cpp', 'unit_0025.cpp'}:
        shutil.copy2(generated / name, old / name)
    (old / 'unit_0090.cpp').write_text('#include "units.hpp"\nL_00342450:\n' + wide.ANCHOR_3D + 'L_003424D8:\n')
    (old / 'unit_0028.cpp').write_text('#include "units.hpp"\nL_001A24E0:\n' + wide.PREFIX_2D + wide.SIX_2D + wide.TAIL_2D + 'L_001A2558:\n')
    (old / 'unit_0001.cpp').write_text('#include "units.hpp"\n// unrelated unchanged unit\n')
    for name in ['at1_widescreen.hpp', 'at1_encounter_gauge.hpp', 'at1_text_overlay.hpp']:
        shutil.copy2(ROOT / 'native' / name, cache['runtime'] / 'runtime/include' / name)
    subprocess.run(['git', '-C', str(cache['runtime']), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(cache['runtime']), '-c', 'user.name=Test fixture',
                    '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'hook ABI fixture'], check=True)
    source = module.source_identity(cache['runtime'], None)
    cache['receipt'].update({'runtime_revision': source['revision'], 'runtime_source': source})
    template = old
    if text in ('prior-text-cache', 'prior-legacy-text-cache'):
        old = tmp_path / 'prior-text-generated'
        if text == 'prior-text-cache':
            txt.instrument(template, old, elf, txt.snapshot(template, elf))
        else:
            legacy = private / 'generated/retail-2f0a3fe2-text-ascii'
            if sum(p.read_text().count('if (ps2::at1_text::observe') for p in legacy.glob('*.cpp')) != 7:
                pytest.skip('genuine historical seven-hook AOT unavailable; fresh nine-hook input is not that oracle')
            old.mkdir()
            for path in template.iterdir():
                source = legacy / path.name if path.name in {*wide.COMPOSITION_UNITS, 'unit_000F.cpp', 'unit_0010.cpp', 'unit_0022.cpp', 'unit_0025.cpp'} else path
                shutil.copy2(source, old / path.name)
        cache['old'] = old
        cache['receipt']['generated'] = str(old)
    cache['elf'] = elf
    cache['compile']['units'] = {p.name: module.LEGACY_FLAGS.copy() for p in old.glob('*.cpp')}
    cache['receipt'].update({'elf_sha256': module.digest(elf),
        'bootstrap_entries': {k: hex(v) for k, v in module.bootstrap_entries(elf).items()},
        'game_compile': cache['compile'], 'game_inputs': module.game_inputs(old, cache['runtime'])})
    prepare_patch_archive(cache, [(p.name + '.obj', ('original:' + p.name).encode()) for p in old.glob('*.cpp')])
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, _ = install_fake_windows_boundary(
        cache, tmp_path, monkeypatch, real_transforms=True, translation_source=template)
    argv += ['--widescreen-hooks', '--game-cache-patch', str(cache['prior'])]
    if text:
        argv += ['--text-hooks']
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    expected = ['unit_0028.cpp', 'unit_0090.cpp', *wide.COMPOSITION_UNITS] + (['unit_000F.cpp', 'unit_0010.cpp', 'unit_0022.cpp', 'unit_0025.cpp'] if text is True else [])
    if text == 'prior-legacy-text-cache':
        expected.extend(('unit_0010.cpp','unit_0022.cpp'))
    assert receipt['game_cache']['rebuilt_units'] == sorted(expected)
    assert receipt['game_cache']['reused_units'] == sorted({p.name for p in old.glob('*.cpp')} - set(expected))
    final = Path(receipt['generated'])
    assert wide.DIV_1 + wide.CALL_3D + wide.DIV_2 in (final / 'unit_0090.cpp').read_text()
    prior_text_hooks = sum(p.read_text().count('if (ps2::at1_text::observe') for p in old.glob('*.cpp'))
    if not text:
        # Wide-only preserves the supplied authenticated text predecessor;
        # a fresh nine-hook input is not the historical seven-hook fixture.
        assert prior_text_hooks in (7, 9)
    assert sum(p.read_text().count('if (ps2::at1_text::observe') for p in final.glob('*.cpp')) == (9 if text else prior_text_hooks)
    hook = receipt['widescreen_hooks']
    transform_receipt = json.loads(Path(hook['receipt']['path']).read_text())
    assert transform_receipt['input']['elf']['sha256'] == module.digest(elf)
    assert transform_receipt['instrumenter_sha256'] == hook['script']['sha256']
    assert 'runtime/include/at1_widescreen.hpp' in receipt['game_inputs']['runtime_headers']
    assert 'runtime/include/at1_encounter_gauge.hpp' in receipt['game_inputs']['runtime_headers']
    assert 'runtime/include/at1_text_overlay.hpp' in receipt['game_inputs']['runtime_headers']
    for mode in ['widescreen', *(['text'] if text else [])]:
        for field in ['binding', 'receipt']:
            record = receipt[mode + '_hooks'][field]
            assert record['sha256'] == module.digest(Path(record['path']))
    assert {p: p.read_bytes() for p in before} == before
    assert 'delta-build' in events and 'configure-import' in events
    assert module.validate_game_cache(destination, cache['runtime'], elf, final, cache['compiler'], cache['compile'])


def install_fastboot_api_fixture(cache, tmp_path, monkeypatch, *, refuse=False):
    """Temporary helper API boundary, NOT the sibling worker's fastboot semantics."""
    for folder in [cache['old'], cache['generated']]:
        (folder / 'unit_0013.cpp').write_text('#include "units.hpp"\n// original title unit\n')
    cache['compile']['units']['unit_0013.cpp'] = module.LEGACY_FLAGS.copy()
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


@pytest.mark.parametrize('prefix', [[], ['--text-hooks'], ['--widescreen-hooks'], ['--text-hooks', '--widescreen-hooks']])
def test_fastboot_api_precedes_wide_fresh_stage_and_reuses_unchanged_archive_objects(game_cache, tmp_path, monkeypatch, prefix):
    cache = game_cache
    script = install_fastboot_api_fixture(cache, tmp_path, monkeypatch)
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, _ = install_fake_windows_boundary(cache, tmp_path, monkeypatch)
    argv += [*prefix, '--fastboot-hooks', '--game-cache-patch', str(cache['prior'])]
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    hooks = receipt['fastboot_hooks']
    assert hooks['execution'] == 'instrument(source, destination, elf)'
    assert hooks['script']['sha256'] == module.digest(script)
    assert hooks['interpreter']['sha256'] == module.digest(Path(sys.executable))
    assert hooks['receipt']['sha256'] == module.digest(Path(hooks['receipt']['path']))
    result = json.loads(Path(hooks['receipt']['path']).read_text())
    final = Path(receipt['generated'])
    stage = Path(hooks['raw_generated'])
    assert result['source'] == str(stage)
    assert stage != final and stage.name == ('text-generated' if '--text-hooks' in prefix else 'raw-generated')
    assert result['hook_count'] == 4 and result['elf_sha256'] == module.digest(cache['elf'])
    assert (final / 'unit.cpp').read_text().count('transformed root unit') == len(prefix)
    assert (stage / 'unit_0013.cpp').read_bytes() == (cache['old'] / 'unit_0013.cpp').read_bytes()
    assert (final / 'unit_0013.cpp').read_bytes() != (stage / 'unit_0013.cpp').read_bytes()
    assert receipt['game_cache']['rebuilt_units'] == sorted(['unit_0013.cpp', *(['unit.cpp'] if prefix else [])])
    assert receipt['game_cache']['objects']['registry.cpp']['prior'] == receipt['game_cache']['objects']['registry.cpp']['result']
    assert {p: p.read_bytes() for p in before} == before
    for mode in ['text', 'widescreen']:
        if '--' + mode + '-hooks' in prefix:
            assert Path(receipt[mode + '_hooks']['receipt']['path']).is_file()
            assert not (stage / (mode + '-hooks-binding.json')).exists()
    assert admit({**cache, 'prior': destination, 'generated': final})


@pytest.mark.parametrize('failure', ['refusal', 'receipt', 'script', 'raw_source'])
def test_fastboot_api_refusal_or_bound_input_drift_never_publishes(game_cache, tmp_path, monkeypatch, failure):
    script = install_fastboot_api_fixture(game_cache, tmp_path, monkeypatch, refuse=failure == 'refusal')
    def tamper(build, generated):
        path = {'receipt': generated / 'fastboot-hooks-receipt.json', 'script': script,
                'raw_source': tmp_path / 'obj/raw-generated/unit_0013.cpp'}[failure]
        path.write_bytes(path.read_bytes() + b'\n')
    argv, events, destination, out = install_fake_windows_boundary(
        game_cache, tmp_path, monkeypatch, tamper_on_build=tamper if failure != 'refusal' else None)
    argv += ['--fastboot-hooks', '--game-cache-patch', str(game_cache['prior'])]
    with pytest.raises((ValueError, RuntimeError), match='unsupported fastboot source|fastboot transform inputs changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'
    if failure == 'refusal':
        assert events == ['translate']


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
    target = Path(os.environ['AGENT_OBJ_DIR']).parent / 'shared-raw-fixture'
    if not target.exists():
        prior = json.loads((private/'native-windows/retail-2f0a3fe2-native-remaster-v16i/build-receipt.json').read_text())
        translator = Path(prior['translator']['path'])
        assert module.digest(translator)==prior['translator']['sha256']
        target.mkdir()
        elf = private/'retail-files/SLPS_256.04'
        assert module.digest(elf)==prior['elf_sha256']
        entries = target/'bootstrap-entries.txt'
        entries.write_text(''.join(f'{v:x}\n' for v in module.bootstrap_entries(elf).values()))
        subprocess.run([str(translator),str(elf),'--entries',str(entries),'--out',str(target)],
                       check=True,capture_output=True,timeout=120)
    return target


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
    extras = ({'native/'+n: 'runtime/include/'+n for n in
               ['at1_fastboot.hpp', 'at1_widescreen.hpp', 'at1_encounter_gauge.hpp']} if desktop else {})
    if desktop:
        extras.update(module.BATTLE_NATIVE_SOURCES)
    for public, staged in {**(module.DESKTOP_NATIVE_SOURCES if desktop else module.POINTER_NATIVE_SOURCES), **extras,
                           'native/at1_text_overlay.hpp': 'runtime/include/at1_text_overlay.hpp'}.items():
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
                     'scene_registry_revision.hpp'):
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
    cache['compile']['units'] = {p.name: module.LEGACY_FLAGS.copy() for p in cache['old'].glob('*.cpp')}
    cache['receipt'].update({'runtime_revision': source['revision'], 'runtime_source': source,
        'elf_sha256': module.digest(elf), 'bootstrap_entries': {k: hex(v) for k, v in module.bootstrap_entries(elf).items()},
        'game_compile': cache['compile'], 'game_inputs': module.game_inputs(cache['old'], cache['runtime'])})
    prepare_patch_archive(cache, [(p.name+'.obj', ('old:'+p.name).encode()) for p in cache['old'].glob('*.cpp')])


@pytest.mark.parametrize('prefix', [[], ['--text-hooks', '--widescreen-hooks', '--fastboot-hooks']])
def test_real_pointer_api_composes_last_and_rebuilds_only_its_actual_units(game_cache, tmp_path, monkeypatch, prefix):
    cache = game_cache
    if '--fastboot-hooks' in prefix:
        install_fastboot_api_fixture(cache, tmp_path, monkeypatch)
    install_actual_pointer_fixture(cache)
    before = {p: p.read_bytes() for p in cache['prior'].rglob('*') if p.is_file()}
    argv, events, destination, _ = install_fake_windows_boundary(cache, tmp_path, monkeypatch)
    argv += [*prefix, '--pointer-hooks', '--game-cache-patch', str(cache['prior'])]
    assert module.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    hooks = receipt['pointer_hooks']
    stage, final = Path(hooks['raw_generated']), Path(receipt['generated'])
    assert stage.name == ('widescreen-generated' if prefix else 'raw-generated')
    assert hooks['execution'] == 'instrument(source, destination, elf)'
    transform = json.loads(Path(hooks['receipt']['path']).read_text())
    assert transform['input']['elf']['sha256'] == module.digest(cache['elf'])
    assert transform['instrumenter_sha256'] == hooks['script']['sha256']
    assert len(transform['hooks']) == 5
    assert set(hooks['staged_adapter_sources']) == set(module.POINTER_NATIVE_SOURCES.values())
    expected = ['unit_0007.cpp', 'unit_0022.cpp', 'unit_0023.cpp', 'unit_0025.cpp', 'unit_006F.cpp']
    assert receipt['game_cache']['rebuilt_units'] == sorted(expected + (['unit.cpp', 'unit_0013.cpp'] if prefix else []))
    assert receipt['game_cache']['objects']['registry.cpp']['prior'] == receipt['game_cache']['objects']['registry.cpp']['result']
    assert (stage / 'units.hpp').read_bytes() == (final / 'units.hpp').read_bytes()
    assert 'at1_pointer_runtime.hpp' in (final / 'unit_0007.cpp').read_text()
    for field in ['receipt', 'script', 'interpreter']:
        assert hooks[field]['sha256'] == module.digest(Path(hooks[field]['path']))
    assert {p: p.read_bytes() for p in before} == before
    assert module.validate_game_cache(destination, cache['runtime'], cache['elf'], final, cache['compiler'], cache['compile'])


@pytest.mark.parametrize('failure', ['unit', 'staged_source', 'receipt', 'raw_source'])
def test_pointer_refusal_or_bound_input_drift_never_publishes(game_cache, tmp_path, monkeypatch, failure):
    cache = game_cache
    install_actual_pointer_fixture(cache)
    if failure == 'unit':
        with (cache['old'] / 'unit_0007.cpp').open('a') as stream:
            stream.write('// unreviewed source rewrite\n')
    if failure == 'staged_source':
        # Even a reviewed dirty runtime cannot compile a different helper than
        # the real instrumenter's source receipt claims.
        path = cache['runtime'] / 'runtime/src/at1_pointer_runtime.cpp'
        path.write_bytes(path.read_bytes() + b'// stale staged helper\n')
        subprocess.run(['git', '-C', str(cache['runtime']), 'add', '.'], check=True)
        subprocess.run(['git', '-C', str(cache['runtime']), '-c', 'user.name=Test fixture',
                        '-c', 'user.email=fixture@example.invalid', 'commit', '-q', '-m', 'reviewed but stale helper'], check=True)
    def tamper(build, generated):
        path = generated / 'pointer-hooks-receipt.json' if failure == 'receipt' else tmp_path / 'obj/raw-generated/unit_0007.cpp'
        path.write_bytes(path.read_bytes() + b'\n')
    argv, events, destination, out = install_fake_windows_boundary(
        cache, tmp_path, monkeypatch, tamper_on_build=tamper if failure in ['receipt', 'raw_source'] else None)
    argv += ['--pointer-hooks', '--game-cache-patch', str(cache['prior'])]
    with pytest.raises((ValueError, RuntimeError), match='unit SHA-256 drift|staged adapter source binding drift|pointer transform inputs changed'):
        module.main()
    assert not destination.exists()
    assert json.loads((out / 'build-receipt.json').read_text())['status'] == 'failed'
    if failure in ['unit', 'staged_source']:
        assert events == ['translate']

@pytest.mark.parametrize('prefix', [[], ['--text-hooks', '--fastboot-hooks', '--widescreen-hooks']])
def test_unified_desktop_builder_actual_chain_and_ten_bound_sources(game_cache, tmp_path, monkeypatch, prefix):
    cache=game_cache
    install_actual_pointer_fixture(cache, desktop=True, raw=bool(prefix))
    # All script/API transformations run for real; only Windows execution is a
    # recording boundary. No native game compile or process launch is claimed.
    argv, events, destination, _ = install_fake_windows_boundary(cache, tmp_path, monkeypatch, real_transforms=True)
    argv += [*prefix, '--pointer-hooks', '--dialogue-pointer-hooks', '--game-cache-patch', str(cache['prior'])]
    assert module.main()==0
    receipt=json.loads((destination/'build-receipt.json').read_text())
    assert list(k for k in receipt if k.endswith('_hooks')) == [
        *(['text_hooks','fastboot_hooks','widescreen_hooks'] if prefix else []),
        'dialogue_pointer_hooks','pointer_hooks','menu_keyboard_hooks']
    final=Path(receipt['generated'])
    transformed=json.loads((final/'pointer-hooks-receipt.json').read_text())
    assert transformed['desktop_modal'] is True
    assert len(transformed['hooks'])==14
    assert set(receipt['pointer_hooks']['staged_adapter_sources'])==set(module.DESKTOP_NATIVE_SOURCES.values())
    for unit in ['unit_0007.cpp','unit_000F.cpp','unit_0010.cpp','unit_006F.cpp']:
        text=(final/unit).read_text()
        assert 'ps2::at1_desktop_pointer::session()' in text
        assert 'ps2::at1_dialogue_pointer::session()' not in text
        assert 'ps2::at1_pointer::session()' not in text
    assert Path(receipt['pointer_hooks']['raw_generated']).name=='dialogue_pointer-generated'
    assert receipt['pointer_hooks']['execution']=='instrument(source, destination, elf, desktop_modal=True)'
    # Tainted staged coordinator is refused even if all generated hashes agree.
    target=cache['runtime']/'runtime/src/at1_desktop_pointer.cpp'
    target.write_bytes(target.read_bytes()+b'// taint\n')
    with pytest.raises(ValueError,match='staged adapter source binding drift'):
        module.validate_pointer_sources(cache['runtime'],transformed)


@pytest.mark.parametrize('prefix', [[], ['--text-hooks', '--fastboot-hooks', '--widescreen-hooks']])
def test_recipe_builder_actual_full_pipeline_and_bound_native_setter(game_cache, tmp_path, monkeypatch, prefix):
    cache = game_cache
    install_actual_pointer_fixture(cache, desktop=True, raw=bool(prefix), recipe=True)
    argv, events, destination, _ = install_fake_windows_boundary(cache, tmp_path, monkeypatch, real_transforms=True)
    argv += [*prefix, '--pointer-hooks', '--dialogue-pointer-hooks', '--recipe-pointer-hooks',
             '--game-cache-patch', str(cache['prior'])]
    assert module.main() == 0
    receipt = json.loads((destination/'build-receipt.json').read_text())
    hooks = receipt['recipe_pointer_hooks']
    final = Path(receipt['generated'])
    transformed = json.loads((final/'recipe-pointer-hooks-receipt.json').read_text())
    assert transformed['desktop_modal'] is True and transformed['default_inert'] is False
    assert transformed['original_setter_adapter_required'] is False
    assert Path(hooks['raw_generated']).name == 'pointer-generated'
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    import instrument_recipe_pointer_units as recipe
    current = (final/'unit_0007.cpp').read_text()
    before = (Path(hooks['raw_generated'])/'unit_0007.cpp').read_text()
    assert recipe.desktop_selector_original(current) == recipe.desktop_selector_original(before)
    assert current.count('.shop_quantity_pressed(') == 6
    assert '.selector_cancel_pressed(' in current
    assert 'session().recipe_observe' in (final/'unit_0084.cpp').read_text()
    assert set(hooks['staged_adapter_sources']) == set(module.RECIPE_DESKTOP_NATIVE_SOURCES.values())
    assert hooks['setter_sources'] == {name: module.file_binding(cache['runtime']/name) for name in
        ('runtime/src/kernel.cpp', 'runtime/include/ps2/recipe_pointer_setter.hpp', 'runtime/include/ps2/items_target_setter.hpp')}
    assert module.validate_game_cache(destination, cache['runtime'], cache['elf'], final, cache['compiler'], cache['compile'])


def test_recipe_builder_requires_single_desktop_owner(tmp_path, monkeypatch):
    monkeypatch.setattr(sys, 'argv', ['build_windows.py', '--runtime', str(tmp_path), '--translator', str(tmp_path),
        '--elf', str(tmp_path), '--generated', str(tmp_path), '--destination', str(tmp_path), '--recipe-pointer-hooks'])
    with pytest.raises(SystemExit) as error:
        module.main()
    assert error.value.code == 2


def test_ui_text_requires_text_hooks_before_touching_inputs(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(sys, 'argv', ['build_windows.py', '--runtime', str(tmp_path/'missing'),
        '--translator', str(tmp_path), '--elf', str(tmp_path), '--generated', str(tmp_path),
        '--destination', str(tmp_path), '--ui-text-hooks'])
    with pytest.raises(SystemExit) as error:
        module.main()
    assert error.value.code == 2
    assert '--ui-text-hooks requires --text-hooks' in capsys.readouterr().err


@pytest.mark.parametrize('pipeline', ['text-ui', 'desktop-ui', 'v9-cache'])
@pytest.mark.parametrize('with_names', [False, True])
def test_actual_ui_snapshot_apply_is_last_and_preserves_composed_cache_inputs(
        game_cache, tmp_path, monkeypatch, pipeline, with_names):
    """Real retail source transforms; only Windows compilation is a fixture."""
    cache = game_cache
    full = pipeline != 'text-ui'
    install_actual_pointer_fixture(cache, desktop=True, raw=True, recipe=True, ru=True)
    if with_names:
        stage_name_sources(cache['runtime'])
        bind_fixture_runtime(cache)
    template = cache['old']
    if pipeline == 'v9-cache':
        private = Path(__import__('os').environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
        v9 = private / 'generated/retail-2f0a3fe2-desktop-v9'
        if not v9.is_dir():
            pytest.skip('private desktop-v9 generated fixture is not available')
        old = tmp_path / 'prior-v9-generated'
        old.mkdir()
        for path in template.iterdir():
            source = v9 / path.name if path.name.startswith('unit_') and path.suffix == '.cpp' else path
            shutil.copy2(source, old / path.name)
        cache['old'] = old
        cache['receipt']['generated'] = str(old)
        cache['receipt']['game_inputs'] = module.game_inputs(old, cache['runtime'])
        prepare_patch_archive(cache, [(p.name+'.obj', ('v9:'+p.name).encode()) for p in old.glob('*.cpp')])
    before = {p: p.read_bytes() for p in [*cache['prior'].rglob('*'), *cache['old'].iterdir()] if p.is_file()}
    argv, events, destination, _ = install_fake_windows_boundary(
        cache, tmp_path, monkeypatch, real_transforms=True, translation_source=template)
    # Deliberately put UI first on argv: transform dependency order is fixed.
    argv += ['--ui-text-hooks', '--text-hooks', '--game-cache-patch', str(cache['prior'])]
    if with_names:
        argv += ['--name-text-hooks']
    if full:
        argv += ['--recipe-pointer-hooks', '--pointer-hooks', '--dialogue-pointer-hooks',
                 '--widescreen-hooks', '--fastboot-hooks']
    assert module.main() == 0
    receipt = json.loads((destination/'build-receipt.json').read_text())
    modes = ['text', *(['fastboot', 'widescreen', 'dialogue_pointer', 'pointer', 'recipe_pointer', 'menu_keyboard'] if full else []), 'ui_text', *(['name_text'] if with_names else [])]
    assert [key for key in receipt if key.endswith('_hooks')] == [mode+'_hooks' for mode in modes]
    hook = receipt['ui_text_hooks']
    stage, final = Path(hook['raw_generated']), Path(receipt['generated'])
    ui_final = Path(receipt['name_text_hooks']['raw_generated']) if with_names else final
    assert stage.name == ('menu_keyboard-generated' if full else 'text-generated')
    assert final != stage and not (stage/'ui_text-hooks-binding.json').exists()
    transformed = json.loads(Path(hook['receipt']['path']).read_text())
    assert transformed['format'] == 'at1-ui-unit-output-v1'
    assert transformed['input']['elf_sha256'] == module.digest(cache['elf'])
    assert set(transformed['hooks']) == {'0013233C', '001324FC', '00132AF0', '00132C0C', '00132E34'}
    assert set(transformed['hooks'].values()) == {'unit_000C.cpp'}
    assert transformed['delegated_metrics'] == ['001321D4', '00132CD8']
    ui_sources = {**module.RU_NATIVE_SOURCES, **module.SYSTEM_NATIVE_SOURCES}
    assert hook['staged_module_sources'] == {ui_sources[name]: value
                                           for name, value in transformed['module_sources'].items()}
    assert receipt['canonical_native_sources'] == module.validate_native_sources(cache['runtime'], ui_text_hooks=True)
    assert set(transformed['module_sources']) == {
        'native/at1_ui_text.hpp', 'native/at1_ui_text.cpp', 'native/at1_text_layout.hpp',
        'native/at1_input_prompts.hpp', 'native/at1_input_prompts.cpp',
        'native/at1_system_menu.hpp', 'native/at1_system_menu.cpp', 'native/at1_native_ui.hpp',
        'native/at1_pc_settings_model.hpp',
    }
    # Exact inverse of ONLY the last UI stage recovers every preceding byte,
    # including widescreen's inlined metric/packet statements and all sidecars.
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_ui_text_units as ui_transform
    direct = ui_transform.inverse_text_layout((ui_final/'unit_000C.cpp').read_text()).removeprefix('#include "at1_ui_text.hpp"\n#include "at1_input_prompts.hpp"\n')
    for pc in transformed['hooks']:
        direct = direct.replace(f'    if (ps2::at1_ui_text::observe(c, 0x{pc}u)) return;\n', '', 1)
    import re
    direct = re.sub(r'^    if \(ps2::at1_input_prompts::observe\(c, 0x[0-9A-F]+u(?:, ps2::at1_ui_text::prompt_source_identity\(c, 0x[0-9A-F]+u\))?\)\) return;\n','',direct,flags=re.M)
    assert direct.encode() == (stage/'unit_000C.cpp').read_bytes()
    system = transformed['system_widgets']
    assert system['entry'] == '002CD860' and system['unit'] == 'unit_0073.cpp'
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_ui_text_units as ui_transform
    prefix = (ui_transform.system_widget_prefix(system['binding']) +
              ui_transform.system_page_prefix(transformed['system_page']['binding']))
    system_source = (ui_final/system['unit']).read_text()
    assert system_source.startswith(prefix)
    system_inverse = system_source[len(prefix):].replace(
        '    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n', '', 1)
    for call in ui_transform.page_insertions(ui_transform.load_profile()).values():
        assert system_inverse.count(call) == 1
        system_inverse = system_inverse.replace(call, '', 1)
    release = 'ps2::at1_system_menu::release_page(c, at1_system_page_binding); '
    assert system_inverse.count(release) == 1
    system_inverse = system_inverse.replace(release, '', 1)
    system_inverse = ui_transform.page_mouse_reads(system_inverse, inverse=True)
    assert system_inverse.encode() == (stage/system['unit']).read_bytes()
    list_unit = 'unit_0005.cpp'
    list_prefix = '#include "at1_system_menu.hpp"\n' + ui_transform.system_page_prefix(transformed['system_page']['binding'])
    list_source = (ui_final/list_unit).read_text()
    assert list_source.startswith(list_prefix)
    list_inverse = list_source[len(list_prefix):]
    insertion = ui_transform.native_list_insertion()
    assert list_inverse.count('L_001163E4:\n' + insertion) == 1
    list_inverse = ui_transform.native_list_original(list_inverse)
    assert list_inverse.encode() == (stage/list_unit).read_bytes()
    for path in stage.iterdir():
        if path.name not in ('unit_000C.cpp', system['unit'], list_unit):
            assert (ui_final/path.name).read_bytes() == path.read_bytes()
    if with_names:
        name_hook = receipt['name_text_hooks']
        name_stage = json.loads(Path(name_hook['receipt']['path']).read_text())
        assert name_stage['hooks'] == {'00116588': 'unit_0005.cpp', '00117640': 'unit_0005.cpp'}
        assert name_stage['outline']['radius_pixels'] == 1
        assert (name_stage['outline']['white_passes'], name_stage['outline']['fill_passes']) == (8, 1)
        assert name_hook['staged_module_sources'] == {
            module.NAME_NATIVE_SOURCES[name]: value for name, value in name_stage['module_sources'].items()}
        inverse = (final/'unit_0005.cpp').read_text().removeprefix('#include "at1_name_text.hpp"\n')
        inverse = inverse.replace('    if (ps2::at1_name_text::observe(c, 0x00116588u)) return;\n', '', 1)
        inverse = inverse.replace('    if (ps2::at1_name_text::next_pass(c)) goto L_00117638;\n', '', 1)
        assert inverse.encode() == (ui_final/'unit_0005.cpp').read_bytes()
        for path in ui_final.iterdir():
            if path.name != 'unit_0005.cpp':
                assert (final/path.name).read_bytes() == path.read_bytes()
        assert sum(p.read_text().count('if (ps2::at1_name_text::observe') for p in final.glob('*.cpp')) == 1
        assert sum(p.read_text().count('if (ps2::at1_name_text::next_pass') for p in final.glob('*.cpp')) == 1
    assert sum(p.read_text().count('if (ps2::at1_text::observe') for p in final.glob('*.cpp')) == 9
    assert sum(p.read_text().count('if (ps2::at1_ui_text::observe') for p in final.glob('*.cpp')) == 5
    for mode in modes:
        for field in ['script', 'interpreter', 'receipt', *(['binding'] if mode in ('text', 'widescreen', 'ui_text', 'name_text') else [])]:
            value = receipt[mode+'_hooks'][field]
            assert value['sha256'] == module.digest(Path(value['path']))
    expected = ['unit_000C.cpp', 'unit_000F.cpp', 'unit_0022.cpp', 'unit_0025.cpp']
    if pipeline == 'desktop-ui':
        expected += ['unit_0005.cpp', 'unit_0007.cpp', 'unit_0008.cpp', 'unit_0010.cpp', 'unit_0013.cpp',
                     'unit_0023.cpp', 'unit_0028.cpp', 'unit_006F.cpp', 'unit_0084.cpp',
                     'unit_0085.cpp', 'unit_0090.cpp']
    elif pipeline == 'v9-cache':
        expected = ['unit_000C.cpp', 'unit_0022.cpp']
    if with_names:
        expected = sorted(set(expected) | {'unit_0005.cpp'})
    expected = sorted(set(expected) | {'unit_0005.cpp', 'unit_0010.cpp', 'unit_0073.cpp'}) # native UI list, named dialogue and original System widgets
    if pipeline == 'desktop-ui':
        # Current menu/preview observers own additional units. Derive the exact
        # rebuild oracle from bytes, independently of the build's cache planner,
        # while retaining the established core-unit coverage assertion.
        changed = {p.name for p in final.glob('unit_*.cpp')
                   if p.read_bytes() != (cache['old']/p.name).read_bytes()}
        assert set(expected) <= changed
        expected = sorted(changed)
    patch = receipt['game_cache']
    assert patch['rebuilt_units'] == sorted(expected)
    assert patch['reused_units'] == sorted({p.name for p in cache['old'].glob('*.cpp')} - set(expected))
    for unit in patch['reused_units']:
        assert patch['objects'][unit]['prior'] == patch['objects'][unit]['result']
    assert {p: p.read_bytes() for p in before} == before
    assert 'ui_text-snapshot' in events and 'ui_text-apply' in events and 'delta-build' in events
    assert module.validate_game_cache(destination, cache['runtime'], cache['elf'], final,
                                      cache['compiler'], cache['compile'])


@pytest.mark.parametrize('artifact', ['binding', 'receipt', 'raw_source', 'staged_source', 'staged_system'])
def test_ui_bound_artifact_drift_never_publishes(game_cache, tmp_path, monkeypatch, artifact):
    cache = game_cache
    stage_ru_sources(cache['runtime'])
    stage_system_sources(cache['runtime'])
    bind_fixture_runtime(cache)
    def tamper(build, generated):
        path = {'binding': generated/'ui_text-hooks-binding.json',
                'receipt': generated/'at1-ui-instrumentation.json',
                'raw_source': tmp_path/'obj/text-generated/unit.cpp',
                'staged_source': cache['runtime']/'runtime/src/at1_ui_text.cpp',
                'staged_system': cache['runtime']/'runtime/src/at1_system_menu.cpp'}[artifact]
        path.write_bytes(path.read_bytes()+b'\n')
    argv, events, destination, out = install_fake_windows_boundary(cache, tmp_path, monkeypatch, tamper_on_build=tamper)
    argv += ['--text-hooks', '--ui-text-hooks']
    with pytest.raises((RuntimeError, ValueError), match='ui_text transform inputs changed|runtime source is modified'):
        module.main()
    assert not destination.exists()
    assert json.loads((out/'build-receipt.json').read_text())['status'] == 'failed'


@pytest.mark.parametrize('mode,source,change', [
    ('ui_text', 'native/at1_ui_text.cpp', 'hash'),
    ('ui_text', 'native/at1_system_menu.cpp', 'hash'),
    ('ui_text', 'native/at1_native_ui.hpp', 'hash'),
    ('ui_text', 'native/at1_native_ui.hpp', 'missing'),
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
    argv += ['--text-hooks', '--ui-text-hooks']
    if mode == 'name_text':
        argv += ['--name-text-hooks']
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


def test_name_hooks_require_ui_before_touching_inputs(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(sys, 'argv', ['build_windows.py', '--runtime', str(tmp_path/'missing'),
        '--translator', str(tmp_path), '--elf', str(tmp_path), '--generated', str(tmp_path),
        '--destination', str(tmp_path), '--text-hooks', '--name-text-hooks'])
    with pytest.raises(SystemExit) as error:
        module.main()
    assert error.value.code == 2
    assert '--name-text-hooks requires --ui-text-hooks' in capsys.readouterr().err


def test_name_sources_are_an_optional_complete_canonical_group(fixture_repo):
    expected = stage_ru_sources(fixture_repo)
    assert module.validate_native_sources(fixture_repo) == expected
    with pytest.raises(ValueError, match='source missing'):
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


@pytest.mark.parametrize('public', module.NAME_NATIVE_SOURCES)
@pytest.mark.parametrize('drift', ['missing', 'bytes', 'symlink'])
def test_every_staged_name_mirror_is_required_even_without_flag(fixture_repo, public, drift):
    stage_ru_sources(fixture_repo)
    stage_name_sources(fixture_repo)
    path = fixture_repo / module.NAME_NATIVE_SOURCES[public]
    if drift == 'bytes':
        path.write_bytes(path.read_bytes()+b'// stale name module\n')
    else:
        path.unlink()
        if drift == 'symlink':
            path.symlink_to(ROOT / public)
    with pytest.raises(ValueError, match='canonical native/runtime source'):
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


def test_alternate_battle_flush_receipts_match_their_version():
    hooks = {pc: 'unit_0001.cpp' for pc in ('001069D0', '001068C0', '00106A90', '00106320')}
    hooks.update({'00118B58': 'unit_0006.cpp', '00116690': 'unit_0005.cpp', '00114A04': 'unit_0005.cpp'})
    for version, admitted, rejected in ((1, '00106B6C', '00106BF4'), (2, '00106BF4', '00106B6C')):
        fmt = f'at1-texture-label-unit-output-v{version}'
        assert module.valid_texture_label_hooks({'format': fmt, 'hooks': {**hooks, admitted: 'unit_0001.cpp'}})
        assert not module.valid_texture_label_hooks({'format': fmt, 'hooks': {**hooks, rejected: 'unit_0001.cpp'}})
    assert not module.valid_texture_label_hooks({'format': 'unknown', 'hooks': hooks})
