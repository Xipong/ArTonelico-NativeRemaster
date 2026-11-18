#!/usr/bin/env python3
"""Private SOURCE reconstruction/Windows compile check; NEVER launches the game.

Run through agent-storage; keep out/source-verification.json and
out/source-verification.zip. --base-repo reconstructs reviewed v10 without .git;
--source-archive verifies/extracts an actual final SOURCE for later rebinding.
Only existing SDKs are reused. No old generated code or game/runtime archives
are accepted. Generated game code/retail bytes are disposable private inputs,
never members of the compact evidence ZIP (which may contain the native EXE).
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import time
import traceback
import zipfile

BASE = '5d1ebbcf133cb3c31df75a294dbe38e30734c1ce'
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
WORKSPACE = Path('/home/xipong/agent-work-main')
STAGES = ('text', 'fastboot', 'widescreen', 'dialogue_pointer', 'pointer', 'recipe_pointer', 'ui_text')


def stages_for(runtime):
    stages = list(STAGES)
    battle = [Path(runtime) / 'runtime' / folder / filename for folder, filename in
              (('include', 'at1_battle_pointer.hpp'), ('src', 'at1_battle_pointer.cpp'))]
    if any(p.exists() or p.is_symlink() for p in battle):
        if not all(p.is_file() and not p.is_symlink() for p in battle):
            raise ValueError('partial or symlink battle module in SOURCE')
        stages.insert(stages.index('ui_text'), 'battle_pointer')
    names = [Path(runtime) / 'runtime' / folder / filename for folder, filename in
             (('include', 'at1_name_text.hpp'), ('src', 'at1_name_text.cpp'))]
    if any(p.exists() or p.is_symlink() for p in names):
        if not all(p.is_file() and not p.is_symlink() for p in names):
            raise ValueError('partial or symlink name module in SOURCE')
        stages.append('name_text')
    slices = [Path(runtime)/'runtime'/sub/(stem+ext)
              for stem in ('at1_native_resources', 'at1_native_lzr', 'at1_native_music')
              for sub,ext in (('include','.hpp'),('src','.cpp'))]
    slices.extend(Path(runtime)/'runtime/include'/name for name in
                  ('at1_audio_contract.hpp','at1_audio_trace.hpp','at1_audio_loop_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc',
                         'at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'))
    codec = Path(runtime)/'runtime/include/at1_audio_codec.hpp'
    music = Path(runtime)/'runtime/src/at1_native_music.cpp'
    if codec.exists() or codec.is_symlink() or (music.is_file() and
            re.search(r'^\s*#\s*include\s*[<"]at1_audio_codec\.hpp[>"]', music.read_text(), re.M)):
        slices.append(codec)
    if any(p.exists() or p.is_symlink() for p in slices):
        if not all(p.is_file() and not p.is_symlink() for p in slices):
            raise ValueError('partial or symlink native slices in SOURCE')
        stages.extend(('resource', 'audio'))
    labels = [Path(runtime)/'runtime'/sub/('at1_texture_labels'+ext)
              for sub, ext in (('include', '.hpp'), ('src', '.cpp'))]
    if any(p.exists() or p.is_symlink() for p in labels):
        if not all(p.is_file() and not p.is_symlink() for p in labels):
            raise ValueError('partial or symlink texture-label module in SOURCE')
        if 'name_text' not in stages:
            raise ValueError('texture-label SOURCE producer requires name_text module')
        stages.append('texture_label')
    return tuple(stages)


def sha(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for data in iter(lambda: stream.read(4 << 20), b''):
            h.update(data)
    return h.hexdigest()


def bound(path):
    return {'size': Path(path).stat().st_size, 'sha256': sha(path)}


def relative(name):
    p = PurePosixPath(name)
    if not name or p.is_absolute() or '..' in p.parts or p.as_posix() != name or '\\' in name or ':' in name:
        raise ValueError('unsafe relative name: ' + name)
    return p


def inventory(root):
    result = {}
    for path in sorted(root.rglob('*')):
        if path.is_symlink():
            raise ValueError('symlink in frozen inputs: ' + str(path))
        if path.is_file():
            result[path.relative_to(root).as_posix()] = bound(path)
    return result


def module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    value = importlib.util.module_from_spec(spec)
    sys.modules[name] = value
    spec.loader.exec_module(value)
    return value


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(Path(path).resolve())], text=True).strip()


def batch_text(directory, commands, temp):
    # No /c command-string quoting tricks: write a real batch file. One pushd
    # owns the CMake drive mapping for BOTH configure and build.
    values = [directory, temp, *(arg for command in commands for arg in command)]
    if any(any(c in str(value) for c in '\r\n%!^&|<>') for value in values):
        raise ValueError('unsupported batch metacharacter in argument')
    lines = ['@echo off', 'setlocal EnableDelayedExpansion',
             'set "TEMP=' + str(temp) + '"', 'set "TMP=%TEMP%"',
             'pushd "' + str(directory) + '"', 'if errorlevel 1 exit /b 2']
    for command in commands:
        lines += [subprocess.list2cmdline([str(a) for a in command]),
                  'if errorlevel 1 (set "RC=!errorlevel!" & popd & exit /b !RC!)']
    return '\r\n'.join(lines + ['popd', 'exit /b 0', ''])


def snapshot_project(project, target):
    """Freeze only Python tool source; never copy dependencies or live runtime."""
    dest = target / 'tools'
    dest.mkdir(parents=True)
    initial = {}
    for path in sorted((project / 'tools').glob('*.py')):
        if path.is_symlink():
            raise ValueError('tool symlink: ' + str(path))
        data = path.read_bytes()
        (dest / path.name).write_bytes(data)
        initial[path.name] = hashlib.sha256(data).hexdigest()
    final = {p.name: sha(p) for p in (project / 'tools').glob('*.py')}
    if initial != final:
        raise ValueError('tools changed while snapshotting; retry after writer settles')
    return initial


def check_binding(runtime, binding):
    if binding.get('base_revision') != BASE or not isinstance(binding.get('files'), dict):
        raise ValueError('wrong frozen v10 runtime binding')
    for name, expected in binding['files'].items():
        if sha(runtime.joinpath(*relative(name).parts)) != expected:
            raise ValueError('runtime binding mismatch: ' + name)
    return len(binding['files'])


def reconstruct(repo, project, source, run):
    config = project / 'config/runtime-ru-opening-v10-binding.json'
    data = config.read_bytes()
    binding = json.loads(data)
    if binding.get('base_revision') != BASE:
        raise ValueError('unexpected runtime base')
    patches = []
    for entry in binding['patches']:
        path = project.joinpath(*relative(entry['path']).parts)
        payload = path.read_bytes()
        if hashlib.sha256(payload).hexdigest() != entry['sha256']:
            raise ValueError('reviewed patch SHA mismatch')
        patches.append((entry['path'], payload))
    runtime = source / 'upstream/runtime'
    runtime.mkdir(parents=True)
    archive = subprocess.check_output(['git', '-C', str(repo), 'archive', BASE])
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        for entry in tar.getmembers():
            relative(entry.name)
            if not (entry.isfile() or entry.isdir()):
                raise ValueError('non-regular base archive member: ' + entry.name)
        tar.extractall(runtime, filter='data')
    for index, (name, payload) in enumerate(patches):
        owned_patch = run / ('reviewed-' + str(index) + '.patch')
        owned_patch.write_bytes(payload)
        subprocess.run(['git', 'apply', '--check', str(owned_patch)], cwd=runtime, check=True)
        subprocess.run(['git', 'apply', str(owned_patch)], cwd=runtime, check=True)
        dest = source.joinpath(*relative(name).parts)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(payload)
    count = check_binding(runtime, binding)
    (source / 'config').mkdir(exist_ok=True)
    (source / 'config/runtime-ru-opening-v10-binding.json').write_bytes(data)
    # These are frozen runtime mirrors, NOT canonical native files under active
    # editing. Instrumenters bind the bytes actually compiled in this check.
    native = source / 'native'
    native.mkdir()
    for root in ('runtime/include', 'runtime/src'):
        for path in (runtime / root).glob('at1_*'):
            if path.is_file():
                shutil.copyfile(path, native / path.name)
    return {'mode': 'reconstructed-v10-runtime/frozen-current-tools', 'final_source_acceptance': False,
            'base_revision': BASE, 'binding': bound(source / 'config/runtime-ru-opening-v10-binding.json'),
            'verified_runtime_binding_files': count, 'patches': binding['patches']}


def extract_source(archive, source, verifier):
    before = bound(archive)
    checked = verifier.verify_archive(archive)
    if checked['kind'] != 'source':
        raise ValueError('expected SOURCE archive, not PLAYER')
    with zipfile.ZipFile(archive) as z:
        required = sum(i.file_size for i in z.infolist())
        if shutil.disk_usage(source.parent).free < required + (2 << 30):
            raise ValueError('insufficient free space for source/native build')
        z.extractall(source)
    if bound(archive) != before:
        raise ValueError('SOURCE archive changed during extraction')
    return {'mode': 'verified-source-archive', 'archive': str(archive), **before,
            'final_source_acceptance': False, 'membership_crc_sha256_verified': True,
            'archive_files': checked['files']}


def compile_contract(native, runtime, generated):
    cache = (native / 'CMakeCache.txt').read_text()
    for name in ('PS2_GAME_LIB', 'PS2_RUNTIME_LIB'):
        if not re.search(r'^' + name + r':FILEPATH=$', cache, re.M):
            raise ValueError('nonempty/imported cache: ' + name)
    records = json.loads((native / 'compile_commands.json').read_text())
    genwin = win(generated).replace('\\', '/').casefold().rstrip('/') + '/'
    runwin = win(runtime).replace('\\', '/').casefold().rstrip('/') + '/'
    cache_dir = re.search(r'^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$', cache, re.M)
    native_prefixes = {win(native).replace('\\', '/').casefold().rstrip('/') + '/'}
    if cache_dir:
        native_prefixes.add(cache_dir[1].replace('\\', '/').casefold().rstrip('/') + '/')
    # CMake emits shader/header translation units into its mapped binary root.
    # Their actual basenames and bytes, not a guessed prefix list, define this
    # exception. A matching basename in a foreign directory is still rejected.
    embedded = {p.name.casefold(): bound(p) for p in native.glob('*.cpp')}
    units, runtime_sources = set(), []
    for record in records:
        name = record['file'].replace('\\', '/')
        low = name.casefold()
        if low.startswith(genwin):
            units.add(name.rsplit('/', 1)[-1])
        elif low.startswith(runwin):
            runtime_sources.append(name[len(runwin):])
        elif not any(low == prefix + base for prefix in native_prefixes for base in embedded):
            raise ValueError('foreign compile source: ' + name)
    expected = {p.name for p in generated.glob('*.cpp')}
    if units != expected or not expected:
        raise ValueError('generated compile source set mismatch')
    game_objects = list((native / 'CMakeFiles/ps2game.dir').rglob('*.obj'))
    runtime_objects = list((native / 'CMakeFiles/ps2runtime.dir').rglob('*.obj'))
    if len(game_objects) != len(expected) or not runtime_objects:
        raise ValueError('fresh object count mismatch')
    # Both archives are new products in our initially empty build directory.
    return {'imported_game_archive': False, 'imported_runtime_archive': False,
            'generated_cpp_compiled': len(expected), 'game_object_count': len(game_objects),
            'runtime_object_count': len(runtime_objects), 'compile_sources_in_owned_tree': True,
            'cmake_generated_cpp': embedded,
            'new_archives': {name: bound(native / name) for name in ('libps2game.a', 'libps2runtime.a')},
            'compile_commands': bound(native / 'compile_commands.json'),
            'cmake_cache': bound(native / 'CMakeCache.txt'), 'ninja_plan': bound(native / 'build.ninja')}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument('--base-repo', type=Path, help='read-only Git object source; v10 patch from --project')
    inputs.add_argument('--source-archive', type=Path, help='final SOURCE ZIP to verify and rebuild without Git')
    parser.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--sdk-root', type=Path, default=WORKSPACE / 'toolchains')
    parser.add_argument('--jobs', type=int, choices=range(2, 5), default=4)
    parser.add_argument('--expected-units', type=int, default=178)
    parser.add_argument('--historical-source', type=Path, help='read-only exclusion/metadata check; never compiled/imported')
    parser.add_argument('--baseline-receipt', type=Path, help='metadata-only comparison of frozen tool hashes; no old artifacts reused')
    args = parser.parse_args()
    if not all(os.environ.get(k) for k in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR')):
        parser.error('run through agent-storage')
    run, out, obj = (Path(os.environ[k]) for k in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR'))
    source = obj / 'Relocated SOURCE Check'
    source.mkdir()
    report = {'format': 'at1-private-source-build-check-v1', 'status': 'started',
              'game_launched': False, 'gs_built': False, 'jobs': args.jobs,
              'runner': bound(Path(__file__)), 'stages': [],
              'retention': 'compact evidence and fresh native EXE/DLLs only; no ELF/generated C++/archives',
              'limitations': ['not a final SOURCE release verdict', 'no game launch or gameplay acceptance',
                              'GS/launcher/package export are outside this check']}
    started = time.monotonic()
    logs = []
    native_lock = None

    def save():
        (out / 'source-verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n')

    def batch(name, directory, commands, timeout=2400):
        directory.mkdir(parents=True, exist_ok=True)
        path = run / (name + '.cmd')
        path.write_bytes(batch_text(win(directory), commands, win(run)).encode('utf-8'))
        log = out / (name + '.log')
        logs.append(log)
        report['stages'].append({'name': name, 'commands': commands, 'status': 'started'})
        save()
        print('START ' + name, flush=True)
        with log.open('wb') as stream:
            result = subprocess.run(['/mnt/c/Windows/System32/cmd.exe', '/d', '/v:on', '/c', win(path)],
                                    stdout=stream, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        report['stages'][-1].update({'status': 'passed' if result.returncode == 0 else 'failed', 'exit_code': result.returncode})
        save()
        if result.returncode:
            raise RuntimeError(name + ' failed: ' + log.read_text(errors='replace')[-5000:])
        print('PASS ' + name, flush=True)

    try:
        if sha(args.elf) != ELF_SHA:
            raise ValueError('unsupported actual retail ELF SHA')
        report['elf'] = {'sha256': ELF_SHA, 'size': args.elf.stat().st_size, 'copied_or_shipped': False}
        frozen = snapshot_project(args.project, source)
        report['verification_tool_snapshot_sha256'] = frozen
        sys.path.insert(0, str(source / 'tools'))
        package = module(source / 'tools/package_port.py', '_at1_source_check_package')
        if args.historical_source:
            check = package.verify_archive(args.historical_source)
            if check['kind'] != 'source':
                raise ValueError('historical exclusion probe requires SOURCE')
            report['historical_source_exclusion_probe'] = {k: check[k] for k in ('kind', 'files', 'size', 'sha256', 'membership_crc_sha256_verified')}
            report['historical_source_exclusion_probe']['used_for_build'] = False
        if args.base_repo:
            report['source'] = reconstruct(args.base_repo, args.project, source, run)
        else:
            # Discard only our temporary tool snapshot; actual archive tools and
            # native mirrors must be the ones used by every compilation stage.
            shutil.rmtree(source / 'tools')
            report['source'] = extract_source(args.source_archive, source, package)
        runtime = source / 'upstream/runtime'
        # In archive mode these are the archive's actual compile tools, not the
        # separate current-project verifier snapshot used only for admission.
        frozen = {p.name: sha(p) for p in sorted((source / 'tools').glob('*.py'))}
        report['snapshot_tool_sha256'] = frozen
        if args.baseline_receipt:
            baseline_bytes = args.baseline_receipt.read_bytes()
            baseline = json.loads(baseline_bytes)
            comparisons = {}
            for key, value in baseline.items():
                if key.endswith('_hooks') and isinstance(value, dict) and 'script' in value:
                    script = value['script']
                    name = Path(script['path']).name
                    comparisons[name] = {'baseline': script['sha256'], 'frozen': frozen.get(name),
                                         'matches': frozen.get(name) == script['sha256']}
            report['baseline_tool_comparison'] = {
                'metadata_only_no_artifact_reuse': True, 'status': baseline.get('status'),
                'receipt_sha256': hashlib.sha256(baseline_bytes).hexdigest(), 'tools': comparisons}
        frozen_inputs = inventory(source)
        (out / 'frozen-source-hashes.json').write_text(json.dumps(frozen_inputs, sort_keys=True, indent=2) + '\n')
        report['frozen_source_inventory'] = bound(out / 'frozen-source-hashes.json')
        build = module(source / 'tools/build_windows.py', '_at1_source_check_build')
        report['validated_native_sources'] = build.validate_native_sources(runtime, ui_text_hooks=True)
        sdk = args.sdk_root.resolve(strict=True)
        import fcntl
        native_lock = (sdk / '.at1-windows-build.lock').open('a+b')
        fcntl.flock(native_lock, fcntl.LOCK_EX)
        clang = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        cmake = sdk / 'cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe'
        ninja = sdk / 'ninja-windows/ninja.exe'
        deps = sdk / 'ps2-native-deps/windows-x64'
        report['toolchain'] = {str(p): bound(p) for p in (clang, cmake, ninja, deps / 'wgpu-native/lib/libwgpu_native.a', deps / 'sdl2/bin/SDL2.dll')}
        report['compiler_target'] = subprocess.check_output([str(clang), '-dumpmachine'], text=True).strip()
        if report['compiler_target'] != 'x86_64-w64-windows-gnu':
            raise ValueError('wrong native compiler target')
        configure = [win(cmake), '-S', win(runtime), '-B', '.', '-G', 'Ninja',
                     '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_OBJECT_PATH_MAX=160',
                     '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DCMAKE_CXX_FLAGS=-ffp-contract=off',
                     '-DCMAKE_CXX_COMPILER=' + win(clang), '-DCMAKE_MAKE_PROGRAM=' + win(ninja),
                     '-DSDL2_DIR=' + win(deps / 'sdl2/lib/cmake/SDL2'),
                     '-DPS2_WGPU_DIR=' + win(deps / 'wgpu-native'),
                     '-DPS2_GAME_LIB=', '-DPS2_RUNTIME_LIB=']
        translator = obj / 't'
        batch('source-translator', translator, [configure + ['-DPS2_GENERATED='],
              [win(cmake), '--build', '.', '--target', 'eerecomp', '--parallel', str(args.jobs)]])
        report['fresh_translator'] = bound(translator / 'eerecomp.exe')
        entries = run / 'bootstrap-entries.txt'
        seeds = build.bootstrap_entries(args.elf)
        if set(seeds) != {'.init', '.fini'}:
            raise ValueError('missing init/fini bootstrap entries')
        entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
        report['bootstrap_entries'] = {k: hex(v) for k, v in seeds.items()}
        raw = obj / 'raw-generated'
        batch('source-generate', translator, [[win(translator / 'eerecomp.exe'), win(args.elf),
              '--entries', win(entries), '--out', win(raw)]])
        count = len(list(raw.glob('*.cpp')))
        if count != args.expected_units:
            raise ValueError(f'generated unit count {count}, expected {args.expected_units}')
        report['fresh_generated_cpp'] = count
        prior = raw
        modes = stages_for(runtime)
        report['instrumentation_stages'] = list(modes)
        slice_native = {'canonical_native_sources': build.validate_native_sources(runtime),
                        'resource_manifest': build.resource_manifest_binding(source),
                        'elf_sha256': sha(args.elf)}
        for index, mode in enumerate(modes):
            script = source / ('tools/instrument_' + mode + '_units.py')
            destination = obj / ('generated-' + mode)
            raw_inputs = build.game_inputs(prior, runtime)
            if mode in ('text', 'widescreen', 'ui_text', 'name_text', 'resource', 'audio', 'texture_label'):
                binding = out / (mode + '-input.json')
                log = out / ('transform-' + mode + '.log')
                logs.append(log)
                with log.open('wb') as stream:
                    for operation in ('snapshot', 'apply'):
                        command = [sys.executable, str(script), operation, '--input', str(prior),
                                   '--elf', str(args.elf), '--binding', str(binding)]
                        if operation == 'apply':
                            command += ['--output', str(destination)]
                        subprocess.run(command, cwd=source, stdout=stream, stderr=subprocess.STDOUT, check=True)
            else:
                receipt = build.apply_api_transform(script, prior, destination, args.elf,
                          **({'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}))
                (out / (mode + '-transform.json')).write_text(json.dumps(receipt, indent=2) + '\n')
                if mode in ('pointer', 'recipe_pointer'):
                    build.validate_pointer_sources(runtime, receipt)
            if mode in build.SLICE_RECEIPTS:
                slice_native[mode+'_hooks'] = {'script': bound(script), 'raw_inputs': raw_inputs,
                    'receipt': bound(destination/build.SLICE_RECEIPTS[mode])}
            if mode in ('text', 'ui_text', 'name_text'):
                slice_native[mode+'_hooks'] = {}
            if mode == 'texture_label':
                mappings = {**build.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp'}
                slice_native['texture_label_hooks'] = {
                    'script': bound(script), 'raw_inputs': raw_inputs,
                    'receipt': bound(destination/build.TEXTURE_LABEL_RECEIPT),
                    'source_files': build.texture_label_source_files(source),
                    'staged_module_sources': {mirror: slice_native['canonical_native_sources'][name]
                                              for name, mirror in mappings.items()}}
            report['stages'].append({'name': 'transform-' + mode, 'status': 'passed', 'script': bound(script)})
            save()
            print('PASS transform-' + mode, flush=True)
            prior = destination
        report['texture_label_hooks'] = build.validate_texture_label_receipt(prior, runtime, slice_native, source)
        report['native_slices'] = build.validate_slice_receipts(prior, runtime, slice_native, source)
        native = obj / 'n'
        report['compiled_game_inputs'] = build.game_inputs(prior, runtime)
        batch('source-native', native, [configure + ['-DPS2_GENERATED=' + win(prior)],
              [win(cmake), '--build', '.', '--target', 'ps2run', '--parallel', str(args.jobs)]])
        report['compile_contract'] = compile_contract(native, runtime, prior)
        if build.game_inputs(prior, runtime) != report['compiled_game_inputs']:
            raise ValueError('generated/header compile inputs changed during build')
        if inventory(source) != frozen_inputs or sha(args.elf) != ELF_SHA:
            raise ValueError('source/ELF changed during build')
        for path, wanted in report['toolchain'].items():
            if bound(Path(path)) != wanted:
                raise ValueError('toolchain changed during build: ' + path)
        payload = out / 'fresh-native'
        payload.mkdir()
        shutil.copyfile(native / 'ps2run.exe', payload / 'ArTonelico.exe')
        shutil.copyfile(deps / 'sdl2/bin/SDL2.dll', payload / 'SDL2.dll')
        for name in ('libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll'):
            shutil.copyfile(clang.parent / name, payload / name)
        report['fresh_payload'] = inventory(payload)
        report['status'] = 'built-no-game-launch'
        report['frozen_inputs_unchanged'] = True
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
        report['traceback_tail'] = traceback.format_exc()[-5000:]
        print(report['error'], file=sys.stderr, flush=True)
    finally:
        if native_lock is not None:
            native_lock.close()
        report['elapsed_seconds'] = round(time.monotonic() - started, 3)
        for log in logs:
            if log.exists():
                # Keep evidence bounded even when compiler diagnostics are large.
                with log.open('rb') as stream:
                    stream.seek(max(0, log.stat().st_size - 32768))
                    tail = stream.read()
                log.with_suffix('.tail.txt').write_bytes(tail)
        save()
        with zipfile.ZipFile(out / 'source-verification.zip', 'w', zipfile.ZIP_DEFLATED) as evidence:
            selected = [out / 'source-verification.json', out / 'frozen-source-hashes.json',
                        *out.glob('*.tail.txt'), *out.glob('*-input.json'), *out.glob('*-transform.json')]
            if (out / 'fresh-native').exists():
                selected += list((out / 'fresh-native').iterdir())
            for path in selected:
                if path.is_file():
                    evidence.write(path, path.relative_to(out).as_posix())
        with zipfile.ZipFile(out / 'source-verification.zip') as evidence:
            if evidence.testzip() is not None:
                raise RuntimeError('evidence ZIP CRC mismatch')
            if json.loads(evidence.read('source-verification.json')) != report:
                raise RuntimeError('evidence receipt readback mismatch')
            for name, wanted in report.get('fresh_payload', {}).items():
                data = evidence.read('fresh-native/' + name)
                if {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()} != wanted:
                    raise RuntimeError('evidence payload readback mismatch: ' + name)
        print(json.dumps({'status': report['status'], 'elapsed_seconds': report['elapsed_seconds'],
                          'out': str(out), 'game_launched': False}), flush=True)
    return 0 if report['status'] == 'built-no-game-launch' else 1


if __name__ == '__main__':
    raise SystemExit(main())
