#!/usr/bin/env python3
"""Private SOURCE archive/Windows compile check; NEVER launches the game.

Set fresh AGENT_RUN_DIR, AGENT_OUT_DIR and AGENT_OBJ_DIR directories; keep
source-verification.json and source-verification.zip from AGENT_OUT_DIR.
--source-archive verifies/extracts a current
SOURCE archive and rebuilds the complete native PC profile without Git.
Only existing SDKs are reused. No old generated code or game/runtime archives
are accepted. Generated game code/retail bytes are disposable private inputs,
never members of the compact evidence ZIP (which may contain the native EXE).
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import time
import traceback
import zipfile

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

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
    if os.name == 'nt':
        return str(Path(path).resolve())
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
    entry = win(runtime.parents[1] / 'native/port_launcher.cpp').replace('\\', '/').casefold()
    units, runtime_sources, entry_compiled, window_compiled = set(), [], False, False
    for record in records:
        name = record['file'].replace('\\', '/')
        low = name.casefold()
        if low.startswith(genwin):
            units.add(name.rsplit('/', 1)[-1])
        elif low == entry:
            if 'AT1_EMBEDDED_PLAYER' not in record.get('command', ''):
                raise ValueError('embedded player compile definition missing')
            entry_compiled = True
        elif low.startswith(runwin):
            runtime_sources.append(name[len(runwin):])
            if low.endswith('/host/main.cpp'):
                if not all(flag in record.get('command', '') for flag in ('AT1_EMBEDDED_PLAYER', 'PS2_GPU', 'PS2_WINDOW')):
                    raise ValueError('native window/GPU player compile definitions missing')
                window_compiled = True
        elif not any(low == prefix + base for prefix in native_prefixes for base in embedded):
            raise ValueError('foreign compile source: ' + name)
    if not entry_compiled or not window_compiled:
        raise ValueError('single embedded native player was not compiled')
    expected = {p.name for p in generated.glob('*.cpp')}
    if units != expected or not expected:
        raise ValueError('generated compile source set mismatch')
    game_objects = list((native / 'CMakeFiles/ps2game.dir').rglob('*.obj'))
    runtime_objects = list((native / 'CMakeFiles/ps2runtime.dir').rglob('*.obj'))
    if len(game_objects) != len(expected) or not runtime_objects:
        raise ValueError('fresh object count mismatch')
    # Both archives are new products in our initially empty build directory.
    return {'imported_game_archive': False, 'imported_runtime_archive': False,
            'embedded_player_compiled': True, 'native_window_gpu_compiled': True,
            'generated_cpp_compiled': len(expected), 'game_object_count': len(game_objects),
            'runtime_object_count': len(runtime_objects), 'compile_sources_in_owned_tree': True,
            'cmake_generated_cpp': embedded,
            'new_archives': {name: bound(native / name) for name in ('libps2game.a', 'libps2runtime.a')},
            'compile_commands': bound(native / 'compile_commands.json'),
            'cmake_cache': bound(native / 'CMakeCache.txt'), 'ninja_plan': bound(native / 'build.ninja')}


def instrument_sources(build, source, runtime, raw, elf, obj, out, native, *, completed=None):
    """Rebuild the mandatory producer chain and retain its authenticated inputs.

    Snapshot bindings are published only after the last transform. Inserting
    them into an intermediate tree changes the next producer's input identity.
    The final tree and its hooks use the same receipt/sidecar contract as the
    ordinary Windows builder, including the authored-effect stage.
    """
    if native.get('build_profile') != 'at1-native-pc-v1' or native.get('elf_sha256') != sha(elf):
        raise ValueError('SOURCE transforms require the bound native PC profile')

    prior, sidecars = raw, {}
    for mode, receipt_name in build.NATIVE_TRANSFORMS:
        script = source / ('tools/instrument_' + mode + '_units.py')
        destination = obj / ('generated-' + mode)
        hooks = {'script': {'path': str(script), **bound(script)},
                 'interpreter': {'path': sys.executable, **bound(sys.executable)},
                 'raw_generated': str(prior), 'raw_inputs': build.game_inputs(prior, runtime)}
        log = None
        if mode in build.NATIVE_API_TRANSFORMS:
            options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
            receipt = build.apply_api_transform(script, prior, destination, elf, **options)
            (out / (mode + '-transform.json')).write_text(json.dumps(receipt, indent=2) + '\n')
            target = destination / receipt_name
            if target.exists():
                if json.loads(target.read_text()) != receipt:
                    raise ValueError(mode + ' instrumenter receipt/return mismatch')
            else:
                with target.open('x', encoding='utf-8') as stream:
                    json.dump(receipt, stream, indent=2)
                    stream.write('\n')
            hooks['execution'] = ('instrument(source, destination, elf, desktop_modal=True)'
                                  if options else 'instrument(source, destination, elf)')
            if mode in ('pointer', 'recipe_pointer', 'menu_keyboard'):
                build.validate_pointer_sources(runtime, receipt, mode=mode)
        else:
            binding = out / (mode + '-hooks-binding.json')
            log = out / ('transform-' + mode + '.log')
            with log.open('wb') as stream:
                for operation in ('snapshot', 'apply'):
                    command = [sys.executable, str(script), operation, '--input', str(prior),
                               '--elf', str(elf), '--binding', str(binding)]
                    if operation == 'apply':
                        command += ['--output', str(destination)]
                        if mode == 'resource':
                            command += ['--runtime', str(runtime)]
                    subprocess.run(command, cwd=source, stdout=stream, stderr=subprocess.STDOUT, check=True)
            sidecars[mode] = binding
            hooks['binding'] = {'path': str(binding), **bound(binding)}
            hooks['execution'] = 'snapshot/apply --input --elf --binding'
        receipt_path = destination / receipt_name
        hooks['receipt'] = {'path': str(receipt_path), **bound(receipt_path)}
        with receipt_path.open('rb') as src, (out / receipt_name).open('xb') as dst:
            shutil.copyfileobj(src, dst)
        if mode == 'authored_effect':
            hooks['asset_instrumenter'] = bound(source / 'tools/instrument_effect_asset_units.py')
            hooks['glyph_instrumenter'] = bound(source / 'tools/instrument_glyph_cache_units.py')
            hooks['hse_screen_instrumenter'] = bound(source / 'tools/instrument_hse_screen_writers.py')
            hooks['hse_timeline_instrumenter'] = bound(source / 'tools/instrument_hse_timeline.py')
            hooks['hse_pose_instrumenter'] = bound(source / 'tools/instrument_hse_pose.py')
        if mode == 'ui_text':
            hooks['source_profile'] = build.ui_source_profile(source)
        if mode == 'texture_label':
            mappings = {**build.TEXTURE_LABEL_NATIVE_SOURCES,
                        'native/at1_native_ui.hpp': 'native/at1_native_ui.hpp'}
            hooks['source_files'] = build.texture_label_source_files(source)
            hooks['staged_module_sources'] = {
                mirror: native['canonical_native_sources'][name] for name, mirror in mappings.items()}
        native[mode + '_hooks'] = hooks
        prior = destination
        if completed:
            completed(mode, hooks, log)
    # Recheck the retained binding before copying it. The destination is fresh;
    # an existing sidecar is a conflicting producer inventory, never reusable.
    for mode, binding in sidecars.items():
        hooks = native[mode + '_hooks']
        expected = {key: value for key, value in hooks['binding'].items() if key != 'path'}
        if bound(binding) != expected:
            raise ValueError(mode + ' snapshot binding changed during composition')
        selected = prior / binding.name
        with binding.open('rb') as src, selected.open('xb') as dst:
            shutil.copyfileobj(src, dst)
        if bound(selected) != expected:
            raise ValueError(mode + ' selected binding copy drift')
        hooks['binding']['path'] = str(selected)
    for mode, receipt_name in build.NATIVE_TRANSFORMS:
        hooks = native[mode + '_hooks']
        selected = prior / receipt_name
        expected = {key: value for key, value in hooks['receipt'].items() if key != 'path'}
        if bound(selected) != expected:
            raise ValueError(mode + ' producer receipt changed in a successor')
        hooks['receipt']['path'] = str(selected)
    build.validate_transform_inputs(native, runtime)
    return prior


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-archive', type=Path, required=True, help='current SOURCE ZIP to verify and rebuild without Git')
    parser.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--sdk-root', type=Path, default=os.environ.get('AT1_SDK_ROOT'),
                        help='Windows toolchain SDK root (or AT1_SDK_ROOT)')
    parser.add_argument('--cmd', default=os.environ.get('AT1_WINDOWS_CMD') or shutil.which('cmd.exe'),
                        help='Windows command interpreter (or AT1_WINDOWS_CMD)')
    parser.add_argument('--jobs', type=int, help='compiler workers (default: available CPU/memory budget)')
    parser.add_argument('--expected-units', type=int, default=178)
    parser.add_argument('--baseline-receipt', type=Path, help='metadata-only comparison of frozen tool hashes; no old artifacts reused')
    args = parser.parse_args()
    if not args.sdk_root or not args.sdk_root.is_dir():
        parser.error('Windows SDK root is unavailable; supply --sdk-root or AT1_SDK_ROOT')
    if not args.cmd or not (Path(args.cmd).is_file() or shutil.which(args.cmd)):
        parser.error('cmd.exe is unavailable; supply --cmd or AT1_WINDOWS_CMD')
    try:
        helpers = module(Path(__file__).with_name('build_workspace.py'), '_at1_source_build_workspace')
        args.jobs = helpers.default_jobs(args.jobs)
    except ValueError as error:
        parser.error(str(error))
    if not all(os.environ.get(k) for k in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR')):
        parser.error('set AGENT_RUN_DIR, AGENT_OUT_DIR and AGENT_OBJ_DIR to fresh work directories')
    run, out, obj = (Path(os.environ[k]) for k in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR', 'AGENT_OBJ_DIR'))
    source = obj / 'Relocated SOURCE Check'
    source.mkdir()
    report = {'format': 'at1-private-source-build-check-v1', 'status': 'started',
              'game_launched': False, 'build_profile': 'at1-native-pc-v1', 'jobs': args.jobs,
              'runner': bound(Path(__file__)), 'stages': [],
              'retention': 'compact evidence and fresh native EXE/DLLs only; no ELF/generated C++/archives',
              'limitations': ['not a final SOURCE release verdict', 'no game launch or gameplay acceptance',
                              'package export is outside this check']}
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
            result = subprocess.run([args.cmd, '/d', '/v:on', '/c', win(path)],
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
        # Compile only the admitted archive's tools and canonical native sources.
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
        report['validated_native_sources'] = build.validate_native_sources(runtime, ui_text_hooks=True,
            name_text_hooks=True, battle_pointer_hooks=True, texture_label_hooks=True)
        sdk = args.sdk_root.resolve(strict=True)
        import fcntl
        native_lock = (sdk / '.at1-windows-build.lock').open('a+b')
        fcntl.flock(native_lock, fcntl.LOCK_EX)
        clang = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        cmake = sdk / 'cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe'
        ninja = sdk / 'ninja-windows/ninja.exe'
        deps = sdk / 'ps2-native-deps/windows-x64'
        hal = module(source / 'tools/build_vulkan_hal.py', '_at1_source_hal')
        hal_library = hal.build(project=source, target=hal.WINDOWS_TARGET,
                                target_dir=obj / 'hal-target', linker=clang, jobs=args.jobs)
        report['toolchain'] = {str(p): bound(p) for p in (clang, cmake, ninja, hal_library, deps / 'sdl2/bin/SDL2.dll')}
        report['compiler_target'] = subprocess.check_output([str(clang), '-dumpmachine'], text=True).strip()
        if report['compiler_target'] != 'x86_64-w64-windows-gnu':
            raise ValueError('wrong native compiler target')
        configure = [win(cmake), '-S', win(runtime), '-B', '.', '-G', 'Ninja',
                     '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_OBJECT_PATH_MAX=160',
                     '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DCMAKE_CXX_FLAGS=-ffp-contract=off',
                     '-DCMAKE_CXX_COMPILER=' + win(clang), '-DCMAKE_MAKE_PROGRAM=' + win(ninja),
                     '-DSDL2_DIR=' + win(deps / 'sdl2/lib/cmake/SDL2'),
                     '-DAT1_HAL_LIBRARY=' + win(hal_library),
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
              '--entries', win(entries), *build.retail_aot_args(sha(args.elf)), '--out', win(raw)]])
        count = len(list(raw.glob('*.cpp')))
        if count != args.expected_units:
            raise ValueError(f'generated unit count {count}, expected {args.expected_units}')
        report['fresh_generated_cpp'] = count
        report['instrumentation_stages'] = [mode for mode, _ in build.NATIVE_TRANSFORMS]
        slice_native = {'canonical_native_sources': report['validated_native_sources'],
                        'resource_manifest': build.resource_manifest_binding(source),
                        'elf_sha256': sha(args.elf), 'build_profile': 'at1-native-pc-v1'}

        def completed_transform(mode, hooks, log):
            if log is not None:
                logs.append(log)
            report[mode + '_hooks'] = hooks
            report['stages'].append({'name': 'transform-' + mode, 'status': 'passed',
                                     'script': hooks['script'], 'receipt': hooks['receipt']})
            save()
            print('PASS transform-' + mode, flush=True)

        prior = instrument_sources(build, source, runtime, raw, args.elf, obj, out, slice_native,
                                   completed=completed_transform)
        report['ui_source_profile'] = build.validate_ui_profile_receipt(prior, slice_native, source)
        report['texture_label_validation'] = build.validate_texture_label_receipt(prior, runtime, slice_native, source)
        report['native_slices'] = build.validate_slice_receipts(prior, runtime, slice_native, source)
        native = obj / 'n'
        report['compiled_game_inputs'] = build.game_inputs(prior, runtime)
        batch('source-native', native, [configure + ['-DPS2_GENERATED=' + win(prior)],
              [win(cmake), '--build', '.', '--target', 'ps2run', '--parallel', str(args.jobs)]])
        report['compile_contract'] = compile_contract(native, runtime, prior)
        if build.game_inputs(prior, runtime) != report['compiled_game_inputs']:
            raise ValueError('generated/header compile inputs changed during build')
        build.validate_transform_inputs(slice_native, runtime)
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
        for log in sorted(set(logs) | set(out.glob('transform-*.log'))):
            if log.exists():
                # Keep evidence bounded even when compiler diagnostics are large.
                with log.open('rb') as stream:
                    stream.seek(max(0, log.stat().st_size - 32768))
                    tail = stream.read()
                log.with_suffix('.tail.txt').write_bytes(tail)
        save()
        producer_evidence = {
            Path(record[field]['path']).name: {k: v for k, v in record[field].items() if k != 'path'}
            for key, record in report.items() if key.endswith('_hooks') and isinstance(record, dict)
            for field in ('receipt', 'binding') if isinstance(record.get(field), dict) and 'path' in record[field]}
        with zipfile.ZipFile(out / 'source-verification.zip', 'w', zipfile.ZIP_DEFLATED) as evidence:
            selected = [out / 'source-verification.json', out / 'frozen-source-hashes.json',
                        *out.glob('*.tail.txt'), *out.glob('*-input.json'), *out.glob('*-transform.json'),
                        *(out / name for name in producer_evidence)]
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
            for name, wanted in producer_evidence.items():
                data = evidence.read(name)
                if {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()} != wanted:
                    raise RuntimeError('evidence producer readback mismatch: ' + name)
            for name, wanted in report.get('fresh_payload', {}).items():
                data = evidence.read('fresh-native/' + name)
                if {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()} != wanted:
                    raise RuntimeError('evidence payload readback mismatch: ' + name)
        print(json.dumps({'status': report['status'], 'elapsed_seconds': report['elapsed_seconds'],
                          'out': str(out), 'game_launched': False}), flush=True)
    return 0 if report['status'] == 'built-no-game-launch' else 1


if __name__ == '__main__':
    raise SystemExit(main())
