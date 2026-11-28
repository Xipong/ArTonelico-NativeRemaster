"""Exercise compiler flags and profile ownership with real CMake/compiler work."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

import pytest


ROOT = Path(__file__).resolve().parents[2]


def load(name):
    spec = importlib.util.spec_from_file_location('_optimization_test_' + name, ROOT / 'tools' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


policy = load('build_optimization')
workspaces = load('build_workspace')
builder = load('build_windows')


def test_aot_scan_reuses_only_identical_bytes(tmp_path, monkeypatch):
    stages = [tmp_path / 'raw', tmp_path / 'next']
    runtime = tmp_path / 'runtime'
    includes = runtime / 'runtime/include'
    includes.mkdir(parents=True)
    for name in ('one.hpp', 'two.hpp'):
        (includes / name).write_bytes(b'// header was read and hashed\n')
    relative = b'#include "one.hpp"\n// stable generated unit\n'
    for stage in stages:
        stage.mkdir()
        (stage / 'unit.cpp').write_bytes(relative)
    monkeypatch.setattr(builder, '_DIRECTIVE_CACHE', {})
    calls = []
    scan = builder._scan_include_directives
    def observe(data):
        calls.append(data)
        return scan(data)
    monkeypatch.setattr(builder, '_scan_include_directives', observe)
    original = builder.game_inputs(stages[0], runtime)
    assert builder.game_inputs(stages[1], runtime) == original
    assert calls.count(relative) == 1

    # Same size and timestamp do not imply identical contents. Check both the
    # reported generated binding and its recomputed runtime dependency edge.
    second = stages[1] / 'unit.cpp'
    stat = second.stat()
    changed = relative.replace(b'one.hpp', b'two.hpp')
    second.write_bytes(changed)
    os.utime(second, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    result = builder.game_inputs(stages[1], runtime)
    assert result['generated_files'] != original['generated_files']
    assert list(result['runtime_headers']) == ['runtime/include/two.hpp']
    assert calls.count(changed) == 1

    (includes / 'two.hpp').unlink()
    with pytest.raises(ValueError, match='missing quoted header two.hpp'):
        builder.game_inputs(stages[1], runtime)


def options(*arguments):
    parser = argparse.ArgumentParser()
    policy.add_arguments(parser)
    return policy.Optimization.from_arguments(parser.parse_args(arguments))


def test_source_export_keeps_optimization_helper_and_untracked_cmake_module(tmp_path):
    exporter = load('package_port')
    binding = load('source_tree_binding')
    project, runtime = tmp_path / 'project', tmp_path / 'runtime'
    (project / 'tools').mkdir(parents=True)
    runtime.mkdir()
    for source in (ROOT / 'tools').glob('*.py'):
        shutil.copyfile(source, project / 'tools' / source.name)
    shutil.copyfile(ROOT / 'upstream/runtime/CMakeLists.txt', runtime / 'CMakeLists.txt')
    subprocess.run(['git', 'init', '-q', str(runtime)], check=True)
    subprocess.run(['git', '-C', str(runtime), 'add', 'CMakeLists.txt'], check=True)
    subprocess.run(['git', '-C', str(runtime), '-c', 'user.name=Fixture', '-c',
                    'user.email=fixture@example.invalid', 'commit', '-qm', 'base'], check=True)
    # A reviewed new module must be captured even before the first commit.
    (runtime / 'cmake').mkdir()
    shutil.copyfile(ROOT / 'upstream/runtime/cmake/optimization.cmake', runtime / 'cmake/optimization.cmake')
    identity = binding.validate(runtime, binding.capture(runtime))
    payload = exporter.Payload()
    exporter.add_project_sources(payload, project)
    exporter.add_source_tree(payload, runtime, identity, 'upstream/runtime')
    exported = tmp_path / 'extracted'
    for name, source in payload.files.items():
        destination = exported / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(source.read_bytes() if isinstance(source, Path) else source)
    assert (exported / 'upstream/runtime/cmake/optimization.cmake').read_bytes() == (
        ROOT / 'upstream/runtime/cmake/optimization.cmake').read_bytes()
    assert 'include(cmake/optimization.cmake)' in (exported / 'upstream/runtime/CMakeLists.txt').read_text()
    # No ambient tools directory: exercise the same absolute-file import used
    # by package_port and the helper's actual command-line policy after export.
    subprocess.run([sys.executable, '-I', '-c', '''
import argparse, importlib.util, sys
spec=importlib.util.spec_from_file_location('exported_builder',sys.argv[1])
driver=importlib.util.module_from_spec(spec);spec.loader.exec_module(driver)
helper=driver.build_optimization_tools()
parser=argparse.ArgumentParser();helper.add_arguments(parser)
value=helper.Optimization.from_arguments(parser.parse_args(['--lto','thin']))
assert value.cmake_options()==['-DAT1_LTO=thin','-DAT1_PGO_GENERATE=','-DAT1_PGO_USE=','-DAT1_PGO_SHA256=']
''', str(exported / 'tools/build_windows.py')], cwd=tmp_path, check=True)


def test_profiles_are_real_cache_inputs_even_when_replaced_at_the_same_path(tmp_path):
    profile = tmp_path / 'campaign.profdata'
    profile.write_bytes(b'first fixture profile')
    first = options('--lto', 'thin', '--pgo-use', str(profile))
    stage = first.stage_profile(tmp_path / 'inputs')
    first_key = workspaces.workspace_key(first.cache_identity())
    # Equal bytes at another caller path share a compiler graph and snapshot.
    copied = tmp_path / 'copied.profdata'
    copied.write_bytes(profile.read_bytes())
    same = options('--lto', 'thin', '--pgo-use', str(copied))
    assert same.cache_identity() == first.cache_identity()
    assert same.stage_profile(tmp_path / 'inputs') == stage
    profile.write_bytes(b'other fixture profile')
    second = options('--lto', 'thin', '--pgo-use', str(profile))
    assert workspaces.workspace_key(second.cache_identity()) != first_key
    assert second.stage_profile(tmp_path / 'inputs') != stage
    assert stage.read_bytes() == b'first fixture profile'
    with pytest.raises(ValueError, match='changed during'):
        first.verify(stage)
    stage.write_bytes(b'corrupt snapshot')
    with pytest.raises(ValueError, match='snapshot changed'):
        same.verify(stage)


def test_default_cache_is_preserved_and_switching_modes_clears_stale_flags(tmp_path):
    ordinary = options()
    assert ordinary.cache_identity() == {}
    assert ordinary.cmake_options() == [
        '-DAT1_LTO=off', '-DAT1_PGO_GENERATE=', '-DAT1_PGO_USE=', '-DAT1_PGO_SHA256=']
    trained = options('--lto', 'thin', '--pgo-generate', str(tmp_path / 'profiles'))
    assert trained.identity()['counter_update'] == 'atomic'
    assert trained.identity()['pgo'] == 'generate'
    assert trained.cache_identity() != ordinary.cache_identity()
    with pytest.raises(SystemExit):
        options('--pgo-generate', 'profiles', '--pgo-use', 'campaign.profdata')


def test_changed_optimization_cannot_import_an_ordinary_game_archive(tmp_path):
    (tmp_path / 'build-receipt.json').write_text(json.dumps({
        'status': 'built', 'platform': 'windows-x64',
        'optimization': options().receipt(),
    }))
    with pytest.raises(ValueError, match='optimization/profile binding drift'):
        builder.validate_game_cache(tmp_path, tmp_path, tmp_path / 'elf', tmp_path,
                                    tmp_path / 'compiler', {}, optimization=options('--lto', 'thin').identity())


def test_archive_flags_bind_profile_bytes_without_binding_a_temporary_staging_root(tmp_path):
    def captured(root, digest):
        build = tmp_path / root
        build.mkdir()
        profile = f'C:/{root}/{digest}.profdata'
        (build / 'compile_commands.json').write_text(json.dumps([{
            'file': 'C:/generated/unit.cpp',
            'arguments': ['C:/clang++.exe', '-c', 'C:/generated/unit.cpp', '-o', 'unit.obj',
                          '-fprofile-use=' + profile, '-DAT1_PGO_PROFILE_SHA256=' + digest],
        }]))
        return builder.game_compile_commands(build, 'C:/generated', 'C:/runtime/include',
                                             'C:/clang++.exe', 'windows-x64', profile)
    first = captured('first', 'a' * 64)
    assert first == captured('other-workspace', 'a' * 64)
    assert first != captured('new-profile', 'b' * 64)


def compiler_tools():
    cmake = os.environ.get('CMAKE') or shutil.which('cmake')
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    if not cmake:
        pytest.skip('CMake is required')
    if len(compiler) != 1 or not shutil.which(compiler[0]):
        pytest.skip('A directly invokable Clang compiler is required')
    version = subprocess.check_output([compiler[0], '--version'], text=True)
    if 'clang' not in version.lower():
        pytest.skip('The ordinary runtime and ThinLTO require Clang')
    return cmake, compiler[0]


def fixture(tmp_path):
    source = tmp_path / 'source'
    source.mkdir()
    (source / 'native.cpp').write_text('static int local_value(int x) { return x * 7 + 5; }\nextern "C" int native_value(int x) { return local_value(x); }\n')
    (source / 'game.cpp').write_text('extern "C" int native_value(int);\nextern "C" int game_value(int x) { return native_value(x) + 4; }\n')
    (source / 'main.cpp').write_text('extern "C" int game_value(int);\nint main() { return game_value(3) != 30; }\n')
    (source / 'tool.cpp').write_text('int main() { return 0; }\n')
    module = (ROOT / 'upstream/runtime/cmake/optimization.cmake').as_posix()
    (source / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.20)
project(OptimizationProbe CXX)
include("{module}")
add_library(native_objects OBJECT native.cpp)
at1_apply_player_optimization(native_objects)
add_library(game STATIC game.cpp $<TARGET_OBJECTS:native_objects>)
at1_apply_player_optimization(game)
add_executable(player main.cpp)
target_link_libraries(player PRIVATE game)
at1_apply_player_optimization(player)
add_executable(translator tool.cpp)
''')
    return source


def configure(source, build, *flags):
    cmake, compiler = compiler_tools()
    command = [cmake, '-S', str(source), '-B', str(build), '-DCMAKE_BUILD_TYPE=Release',
               '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DCMAKE_CXX_COMPILER=' + compiler]
    for tool, variable in [('AR', 'CMAKE_AR'), ('RANLIB', 'CMAKE_RANLIB')]:
        if os.environ.get(tool):
            command.append('-D' + variable + '=' + os.environ[tool])
    if shutil.which('ld.lld'):
        command.append('-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld')
    return subprocess.run([*command, *flags], capture_output=True, text=True, timeout=120)


def test_thinlto_crosses_native_and_game_archives_without_changing_build_tools(tmp_path):
    source, build = fixture(tmp_path), tmp_path / 'build'
    result = configure(source, build, '-DAT1_LTO=thin')
    assert result.returncode == 0, result.stdout + result.stderr
    cmake, _ = compiler_tools()
    subprocess.run([cmake, '--build', str(build), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    executable = build / ('player.exe' if os.name == 'nt' else 'player')
    subprocess.run([str(executable)], check=True)
    commands = json.loads((build / 'compile_commands.json').read_text())
    for entry in commands:
        command = entry.get('command') or ' '.join(entry['arguments'])
        if Path(entry['file']).name == 'tool.cpp':
            assert '-flto' not in command
        else:
            assert '-flto=thin' in command
            assert '-ffast-math' not in command and '-march=native' not in command
    if os.name != 'nt' and shutil.which('objdump'):
        assembly = subprocess.check_output(['objdump', '-d', str(executable)], text=True)
        main = re.search(r'^[0-9a-f]+ <main>:\n(.*?)(?:\n\n|\Z)', assembly, re.M | re.S)
        assert main and 'game_value' not in main[1]
    result = configure(source, build, '-DAT1_LTO=off')
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([cmake, '--build', str(build), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    subprocess.run([str(executable)], check=True)
    commands = json.loads((build / 'compile_commands.json').read_text())
    assert all('-flto' not in (entry.get('command') or ' '.join(entry['arguments'])) for entry in commands)
    if os.name != 'nt' and shutil.which('objdump'):
        assembly = subprocess.check_output(['objdump', '-d', str(executable)], text=True)
        main = re.search(r'^[0-9a-f]+ <main>:\n(.*?)(?:\n\n|\Z)', assembly, re.M | re.S)
        assert main and 'game_value' in main[1]


def test_cmake_rejects_bad_profile_and_stale_digest_instead_of_ignoring_pgo(tmp_path):
    source = fixture(tmp_path)
    profile = tmp_path / 'invalid.profdata'
    profile.write_bytes(b'not an LLVM profile')
    result = configure(source, tmp_path / 'bad', '-DAT1_PGO_USE=' + str(profile))
    assert result.returncode != 0
    assert ('cannot build the requested' in result.stdout + result.stderr
            or 'ignores LLVM profile input' in result.stdout + result.stderr)
    result = configure(source, tmp_path / 'digest', '-DAT1_PGO_USE=' + str(profile), '-DAT1_PGO_SHA256=' + '0' * 64)
    assert result.returncode != 0
    assert 'differs from the build input binding' in result.stdout + result.stderr


def test_pgo_training_and_use_with_matching_llvm_tools(tmp_path):
    cmake, compiler = compiler_tools()
    version = subprocess.check_output([compiler, '--version'], text=True)
    major = re.search(r'clang version (\d+)', version)
    candidates = [os.environ.get('LLVM_PROFDATA')]
    if major:
        candidates.append(shutil.which('llvm-profdata-' + major[1]))
    candidates.extend([str(Path(compiler).resolve().with_name('llvm-profdata')), shutil.which('llvm-profdata')])
    profdata = None
    for candidate in candidates:
        if candidate and shutil.which(candidate):
            found = subprocess.check_output([candidate, '--version'], text=True)
            tool_major = re.search(r'LLVM version (\d+)', found)
            if major and tool_major and major[1] == tool_major[1]:
                profdata = candidate
                break
    if not profdata:
        pytest.skip('Matching llvm-profdata is required for the PGO training round trip')
    source, build = fixture(tmp_path), tmp_path / 'training'
    profiles = tmp_path / 'profiles'
    profiles.mkdir()
    result = configure(source, build, '-DAT1_PGO_GENERATE=' + str(profiles))
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([cmake, '--build', str(build), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    subprocess.run([str(build / ('player.exe' if os.name == 'nt' else 'player'))], check=True)
    raw = sorted(profiles.glob('*.profraw'))
    assert raw, 'The selected driver accepted PGO flags without emitting a training profile'
    merged = tmp_path / 'campaign.profdata'
    subprocess.run([profdata, 'merge', '-o', str(merged), *map(str, raw)], check=True, capture_output=True)
    optimized = tmp_path / 'optimized'
    relocated = tmp_path / 'other-workspace' / 'source'
    shutil.copytree(source, relocated)
    result = configure(relocated, optimized, '-DAT1_LTO=thin', '-DAT1_PGO_USE=' + str(merged))
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([cmake, '--build', str(optimized), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    subprocess.run([str(optimized / ('player.exe' if os.name == 'nt' else 'player'))], check=True)
    before = policy.digest(merged)
    commands_before = (optimized / 'compile_commands.json').read_text()
    assert 'AT1_PGO_PROFILE_SHA256=' + before in commands_before
    # Direct CMake users have no content-addressed Python workspace. Replacing
    # the profile at one path must still make the real build reconfigure and
    # compile against the new counters instead of reusing the old objects.
    subprocess.run([str(build / ('player.exe' if os.name == 'nt' else 'player'))], check=True)
    subprocess.run([profdata, 'merge', '-o', str(merged), *map(str, sorted(profiles.glob('*.profraw')))],
                   check=True, capture_output=True)
    after = policy.digest(merged)
    assert after != before
    subprocess.run([cmake, '--build', str(optimized), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    commands_after = (optimized / 'compile_commands.json').read_text()
    assert 'AT1_PGO_PROFILE_SHA256=' + after in commands_after
    assert 'AT1_PGO_PROFILE_SHA256=' + before not in commands_after

    # Keep the function name but change the instrumented CFG. The compiler
    # must reject the real, indexed-but-stale training data, not silently
    # discard the counter and release a mislabeled optimized build.
    (relocated / 'game.cpp').write_text('''extern "C" int native_value(int);
extern "C" int game_value(int x) {
    if (x < 0) return 0;
    return native_value(x) + 4;
}
''')
    stale = subprocess.run([cmake, '--build', str(optimized), '--parallel', '2'],
                           capture_output=True, text=True, timeout=180)
    assert stale.returncode != 0, stale.stdout + stale.stderr
    assert 'hash mismatch' in (stale.stdout + stale.stderr), stale.stdout + stale.stderr
