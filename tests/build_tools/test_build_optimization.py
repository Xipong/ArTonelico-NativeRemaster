"""Exercise compiler flags and profile ownership with real CMake/compiler work."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[2]


def test_shared_inputs_preserve_player_receipt_and_workspace_key(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    from build_windows import build_optimization_tools

    tools = build_optimization_tools()
    parser = argparse.ArgumentParser()
    tools.add_arguments(parser)

    def parse(*args):
        return tools.Optimization.from_arguments(parser.parse_args(list(map(str, args))))

    assert parse().cache_identity() == {}
    training = tmp_path / 'training'
    assert parse('--pgo-generate', training).cache_identity() == {'optimization': {
        'format': 'at1-build-optimization-v1', 'lto': 'off', 'pgo': 'generate',
        'output': str(training.resolve()), 'counter_update': 'atomic'}}
    profile, other = tmp_path / 'input.profdata', tmp_path / 'copy.profdata'
    profile.write_bytes(b'first')
    other.write_bytes(b'first')
    use = parse('--lto', 'thin', '--pgo-use', profile)
    identity = {'format': 'at1-build-optimization-v1', 'lto': 'thin', 'pgo': 'use',
                'profile_sha256': hashlib.sha256(b'first').hexdigest()}
    assert use.receipt() == {'identity': identity, 'profile_input': str(profile.resolve())}
    assert use.cache_identity() == {'optimization': identity}
    assert parse('--lto', 'thin', '--pgo-use', other).cache_identity() == use.cache_identity()
    profile.write_bytes(b'second')
    assert parse('--lto', 'thin', '--pgo-use', profile).cache_identity() != use.cache_identity()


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
    module = (ROOT / 'upstream/runtime/core/cmake/optimization.cmake').as_posix()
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
    result = configure(source, build, '-DAT1_LTO=off')
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([cmake, '--build', str(build), '--parallel', '2'], check=True, capture_output=True, timeout=180)
    subprocess.run([str(executable)], check=True)
    commands = json.loads((build / 'compile_commands.json').read_text())
    assert all('-flto' not in (entry.get('command') or ' '.join(entry['arguments'])) for entry in commands)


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
    before = hashlib.sha256(merged.read_bytes()).hexdigest()
    commands_before = (optimized / 'compile_commands.json').read_text()
    assert 'AT1_PGO_PROFILE_SHA256=' + before in commands_before
    # Direct CMake users have no content-addressed Python workspace. Replacing
    # the profile at one path must still make the real build reconfigure and
    # compile against the new counters instead of reusing the old objects.
    subprocess.run([str(build / ('player.exe' if os.name == 'nt' else 'player'))], check=True)
    subprocess.run([profdata, 'merge', '-o', str(merged), *map(str, sorted(profiles.glob('*.profraw')))],
                   check=True, capture_output=True)
    after = hashlib.sha256(merged.read_bytes()).hexdigest()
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


def test_game_pch_uses_only_a_matching_prefix_and_reclassifies(tmp_path):
    """Exercise CMake and Ninja regeneration without requiring retail game data."""
    cmake, compiler = compiler_tools()
    ninja = shutil.which('ninja')
    if not ninja:
        pytest.skip('Ninja is required for automatic regeneration')
    generated, build = tmp_path / 'generated', tmp_path / 'obj'
    generated.mkdir()
    prefix = '#include "at1_effect_camera.hpp"\n'
    unit = generated / 'unit_0000.cpp'
    unit.write_text(prefix + '#include "units.hpp"\n')
    (generated / 'unit_0001.cpp').write_text('#include "units.hpp"\n')
    (generated / 'unit_0002.cpp').write_text(prefix)
    # Only the configure step needs these targets. Do not download or link an SDK.
    archive = tmp_path / 'libfixture.a'
    archive.touch()
    (tmp_path / 'SDL2Config.cmake').write_text(
        'add_library(SDL2::SDL2 SHARED IMPORTED)\n'
        'set_target_properties(SDL2::SDL2 PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_LIST_DIR}/SDL2.dll" '
        'IMPORTED_IMPLIB "${CMAKE_CURRENT_LIST_DIR}/libfixture.a")\n')
    subprocess.run([cmake, '-G', 'Ninja', '-S', ROOT / 'upstream/runtime', '-B', build,
                    '-DCMAKE_CXX_COMPILER=' + compiler, '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
                    '-DPS2_GENERATED=' + str(generated), '-DSDL2_DIR=' + str(tmp_path),
                    '-DAT1_VULKAN_LIBRARY=' + str(archive)], check=True)

    def plan():
        records = json.loads((build / 'compile_commands.json').read_text())
        return [r['command'] for r in records if Path(r['file']).name == unit.name]

    commands = plan()
    assert len(commands) == 1 and 'ps2game_camera.dir' in commands[0]
    unit.write_text('#include "units.hpp"\n' + prefix)
    subprocess.run([ninja, '-C', build, 'build.ninja'], check=True)
    commands = plan()
    assert len(commands) == 1 and 'ps2game.dir' in commands[0]
