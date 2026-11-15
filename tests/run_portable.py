#!/usr/bin/env python3
"""Run repository-local CPU/build-fixture tests and report untested scopes.

Each suite receives fresh scratch directories. No user SDK layout, game saves,
network, Windows interop, or installed game is required. This is not gameplay
acceptance; the historical platform/retail suites remain available separately.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'
# These are source/tool prerequisites, not an allowlist of passing assertions.
# New test modules are included automatically and failures remain failures.
EXCLUDED = {
    **dict.fromkeys(('test_gpu_page_cache.py', 'test_gpu_pipeline_upload_coverage.py',
                    'test_gpu_present_ack.py', 'test_gpu_upload_batch.py',
                    'test_native_hd.py', 'test_shader_startup.py'),
                   'Requires separately supplied WGPU SDK headers; no GPU validation in this runner.'),
    **dict.fromkeys(('test_port_launcher.py', 'test_launcher_frontend.py', 'test_texture_localization.py'),
                   'Requires Windows compiler/process/desktop interop.'),
    **dict.fromkeys(('test_native_external_dialogue.py', 'test_native_mirrored_balloon.py',
                    'test_native_resources.py', 'test_native_ru_presentation.py',
                    'test_native_text_heap_query.py', 'test_native_text_overlay.py',
                    'test_native_ui_text.py', 'test_native_input_prompts.py',
                    'test_native_name_text.py', 'test_native_opening_payload.py'),
                   'Requires historical retail AOT, RPK and/or authored translation fixtures outside the repository.'),
    'test_game_data_real.py': 'Standalone full imported-game payload check; disc.at1pak is not supplied here.',
    'test_external_gs.py': 'Requires historical runtime Git revisions and external GS build fixtures.',
    'test_help_texture_native.py': 'Requires prior Windows PLAYER receipt and retail HELP texture fixture.',
    'test_inspect_art_trace.py': 'Requires previously captured retail art trace outside the repository.',
    'test_native_art_trace.py': 'Requires historical capture/retail artifacts and Windows interop.',
    'test_audio_cpu.py': 'Historical runner hardcodes private runtime and Windows SDK paths.',
    'test_native_ee_load.py': 'Historical runner hardcodes private runtime and Windows SDK paths.',
    'test_native_font_raster.py': 'Historical runner hardcodes private runtime headers and Windows GDI toolchain.',
    'test_native_slice_pipeline.py': 'Requires historical composed AOT/cache fixtures, including native ADX sources.',
    'test_native_state_layout.py': 'Historical runner hardcodes private runtime and Clang paths.',
}
DESELECTED = {
    'test_video_options.py::NativeContract::test_patch_embeds_the_exact_executed_helper_and_applies':
        'Requires historical Git revision 5d1ebbc and its SDL headers; remaining video tests execute.',
    'test_readback_profile.py::ReadbackProfileCPU::test_enabled_actual_gpu_fake_api_modes_and_fallbacks':
        'Requires separately supplied WGPU SDK headers; remaining CPU profiler tests execute.',
}


def digest(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def summary(xml: Path) -> dict:
    root = ET.parse(xml).getroot()
    cases = root.findall('.//testcase')
    return {'tests': len(cases), 'failures': len(root.findall('.//failure')),
            'errors': len(root.findall('.//error')), 'skipped': len(root.findall('.//skipped')),
            'skip_reasons': sorted({node.get('message', '') for node in root.findall('.//skipped')})}


def environment(directory: Path, compiler: str) -> dict:
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('AGENT_', 'AT1_', 'PS2_')) and k != 'WINDOWS_CXX'}
    for name, variable in (('run', 'AGENT_RUN_DIR'), ('out', 'AGENT_OUT_DIR'),
                           ('obj', 'AGENT_OBJ_DIR'), ('tmp', 'TMPDIR')):
        target = directory / name
        target.mkdir(parents=True)
        env[variable] = str(target)
    env.update(CXX=compiler, PYTHONDONTWRITEBYTECODE='1', PYTEST_DISABLE_PLUGIN_AUTOLOAD='1',
               AT1_RUNTIME=str(RUNTIME), AT1_RUNTIME_ROOT=str(RUNTIME),
               AT1_RUNTIME_INCLUDE=str(RUNTIME / 'runtime/include'),
               PS2_RUNTIME_PORT=str(RUNTIME), PS2_RUNTIME_SOURCE=str(RUNTIME))
    return env


def generate_aot(directory: Path, compiler: str, elf: Path) -> dict:
    """Build the standalone translator; this does not relax runtime Clang requirements."""
    directory.mkdir()
    sys.path.insert(0, str(ROOT / 'tools'))
    from build_windows import bootstrap_entries
    from game_source_bindings import UI_PROFILE_PATH, load_profile
    import instrument_resource_units as resource_hooks
    source = elf.read_bytes()
    load_profile().validate(source)
    seeds = bootstrap_entries(elf)
    binary, generated = directory / 'eerecomp', directory / 'generated-raw'
    generated.mkdir()
    entries = generated / 'bootstrap-entries.txt'
    # Use the production discovery and serialization order. Omitting .init and
    # .fini changes reachable code and direct-entry IDs in other EE units.
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    sources = [RUNTIME / 'recomp' / name for name in
               ('main.cpp', 'r5900.cpp', 'elf.cpp', 'analysis.cpp', 'codegen.cpp', 'eerecomp_gen.cpp', 'snr2.cpp')]
    bound = [*sources, *(RUNTIME / 'recomp').glob('*.hpp'), *(RUNTIME / 'runtime/include').rglob('*.hpp'),
             ROOT / 'tools/build_windows.py', UI_PROFILE_PATH,
             ROOT / 'tools/instrument_resource_units.py', ROOT / 'tools/instrument_fastboot_units.py',
             *(ROOT / name for name in resource_hooks.profiles.adapter_sources(ROOT))]
    receipt = {'scope': 'Production-seeded retail EE translation and resource source bindings; no runtime/game execution.',
               'elf_sha256': hashlib.sha256(source).hexdigest(),
               'compiler_sha256': digest(Path(compiler)),
               'sources': {str(p.relative_to(ROOT)): digest(p) for p in sorted(bound)},
               'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
               'bootstrap_entries_file': {'path': str(entries), 'sha256': digest(entries)},
               'commands': [], 'status': 'started'}
    commands = [[compiler, '-std=c++20', '-O2', '-I' + str(RUNTIME / 'runtime/include'),
                 *map(str, sources), '-o', str(binary)],
                [str(binary), str(elf), '--entries', str(entries), '--out', str(generated)]]
    env = environment(directory, compiler)
    try:
        for command, name in zip(commands, ('build.log', 'generate.log')):
            receipt['commands'].append(command)
            with (directory / name).open('wb') as stream:
                subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=300)
        if digest(elf) != receipt['elf_sha256'] or any(digest(ROOT / p) != value for p, value in receipt['sources'].items()):
            raise RuntimeError('translator sources or ELF changed during generation')
        if digest(entries) != receipt['bootstrap_entries_file']['sha256']:
            raise RuntimeError('bootstrap entries changed during generation')
        if (not list(generated.glob('unit_*.cpp')) or
                not (generated / 'table.cpp').is_file() or not (generated / 'units.hpp').is_file()):
            raise RuntimeError('translator did not produce units and registry')
        files = {p.name: p.read_bytes() for p in sorted(generated.iterdir()) if p.is_file()}
        # This real consumer's existing body hashes and dispatch IDs reject an
        # unseeded translation even though the translator itself exits zero.
        binding = resource_hooks.validate(files, elf)
        receipt.update(status='passed', eerecomp_sha256=digest(binary),
                       generated_cpp_count=len(list(generated.glob('*.cpp'))),
                       generated_sha256=binding['files'], resource_source_binding=binding)
    except Exception as error:
        receipt.update(status='failed', error=str(error))
    (directory / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return receipt


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, help='new directory for logs/receipts; default is a fresh temporary directory')
    parser.add_argument('--compiler', help='host C++20 compiler executable (default: clang++ or g++)')
    parser.add_argument('--suite', action='append', default=[], help='run one included test module; may repeat')
    parser.add_argument('--aot', action='store_true', help='also build the EE translator and regenerate from the exact retail ELF')
    parser.add_argument('--elf', type=Path, default=ROOT / 'game-data/boot.elf')
    parser.add_argument('--list', action='store_true', help='print selection and exclusions without running anything')
    args = parser.parse_args()
    discovered = {p.name: p for p in sorted((ROOT / 'tests').glob('test_*.py'))}
    selected = {name: path for name, path in discovered.items() if name not in EXCLUDED}
    if args.suite:
        requested = {Path(name).name for name in args.suite}
        if not requested <= selected.keys():
            parser.error('unknown or nonportable suites: ' + ', '.join(sorted(requested - selected.keys())))
        selected = {name: path for name, path in selected.items() if name in requested}
    report = {'scope': 'Portable CPU, source bindings and build/export fixtures; no full game/GPU/Windows acceptance.',
              'selected': list(selected), 'excluded_suites': {n: EXCLUDED[n] for n in discovered if n in EXCLUDED},
              'deselected_tests': DESELECTED, 'suites': [], 'status': 'started'}
    if args.list:
        print(json.dumps(report, indent=2))
        return 0
    compiler = shutil.which(args.compiler) if args.compiler else shutil.which('clang++') or shutil.which('g++')
    if not compiler or importlib.util.find_spec('pytest') is None:
        parser.error('a host C++20 compiler and pytest are required; see docs/portable-validation.md')
    output = args.output.resolve() if args.output else Path(tempfile.mkdtemp(prefix='at1-portable-'))
    if args.output:
        output.mkdir(parents=True, exist_ok=False)
    report['output'], report['compiler'] = str(output), compiler
    started = time.monotonic()
    for name, path in selected.items():
        directory = output / path.stem
        env = environment(directory, compiler)
        command = [sys.executable, '-B', '-m', 'pytest', '-q', '-rs', str(path),
                   '--junitxml=' + str(directory / 'results.xml')]
        command.extend('--deselect=tests/' + node for node in DESELECTED if node.startswith(name + '::'))
        entry = {'suite': name, 'command': command, 'status': 'failed'}
        began = time.monotonic()
        try:
            with (directory / 'pytest.log').open('wb') as stream:
                result = subprocess.run(command, cwd=ROOT, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=600)
            entry.update(returncode=result.returncode, **summary(directory / 'results.xml'))
            if result.returncode == 0 and not entry['failures'] and not entry['errors']:
                entry['status'] = 'skipped' if entry['skipped'] == entry['tests'] else 'passed'
        except Exception as error:
            entry['error'] = str(error)
        entry['elapsed_seconds'] = round(time.monotonic() - began, 3)
        report['suites'].append(entry)
        print(f"{name}: {entry['status']} ({entry.get('tests', 0)} tests, {entry.get('skipped', 0)} skipped)", flush=True)
        (output / 'summary.json').write_text(json.dumps(report, indent=2) + '\n')
    if args.aot:
        try:
            report['aot'] = generate_aot(output / 'aot', compiler, args.elf.resolve(strict=True))
        except Exception as error:
            report['aot'] = {'status': 'failed', 'error': str(error)}
    report['totals'] = {key: sum(s.get(key, 0) for s in report['suites'])
                        for key in ('tests', 'failures', 'errors', 'skipped')}
    report['totals']['passed'] = report['totals']['tests'] - sum(
        report['totals'][key] for key in ('failures', 'errors', 'skipped'))
    report['status'] = 'passed' if all(s['status'] in ('passed', 'skipped') for s in report['suites']) and report.get('aot', {}).get('status', 'passed') == 'passed' else 'failed'
    report['elapsed_seconds'] = round(time.monotonic() - started, 3)
    (output / 'summary.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f"{report['status']}: {output / 'summary.json'}")
    return 0 if report['status'] == 'passed' else 1


if __name__ == '__main__':
    raise SystemExit(main())
