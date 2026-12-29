#!/usr/bin/env python3
"""Run repository-local CPU/build-fixture tests and report untested scopes.

Each suite receives fresh scratch directories. No user SDK layout, game saves,
network, Windows interop, or installed game is required. This is not gameplay
acceptance; the historical platform/retail suites remain available separately.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import selectors
import shutil
import signal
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
    **dict.fromkeys(('tests/test_port_launcher.py', 'tests/test_embedded_player_startup.py',
                    'tests/test_native_pc_font_catalog_gdi.py'),
                   'Requires Windows compiler/process/desktop interop.'),
    **dict.fromkeys(('tests/test_native_external_dialogue.py', 'tests/test_native_mirrored_balloon.py',
                    'tests/test_native_resources.py', 'tests/test_native_ru_presentation.py',
                    'tests/test_native_text_overlay.py',
                    'tests/test_native_ui_text.py', 'tests/test_native_input_prompts.py',
                    'tests/test_native_name_text.py', 'tests/test_native_opening_payload.py'),
                   'Requires historical retail AOT, RPK and/or authored translation fixtures outside the repository.'),
    'tests/test_help_texture_native.py': 'Requires prior Windows PLAYER receipt and retail HELP texture fixture.',
}
# Fixture and vendored sources are not active suite directories.
NON_SUITE_DIRECTORIES = frozenset(('fixtures', 'vendor', '__pycache__'))
SUITE_TIMEOUT = 600
LOG_LIMIT = 16_384
EXCERPT_LIMIT = 4_096
TRUNCATED = '\n... output truncated ...\n'
# Cover the path spellings used by Python exceptions, pytest and host compiler
# diagnostics. Keep locations under the checkout/output as portable aliases.
ABSOLUTE_PATH = re.compile(
    r'''(?P<quote>['"])(?:[A-Za-z]:[\\/]|\\\\|/|~[/\\])(?:(?!(?P=quote))[^\r\n])*(?P=quote)'''
    r'''|(?:(?<![\w/>])|(?<=-I)|(?<=-L))(?:[A-Za-z]:[\\/]|\\\\|~[/\\]|/)[^\s'"<>:;,)}\]]+'''
)
ABSOLUTE_LOCATION = re.compile(r'(?m)^(?P<indent>[ \t]*)(?:[A-Za-z]:[\\/]|\\\\|/)[^\r\n]*?(?=:\d+[:\s])')


def discover_suites() -> dict[str, Path]:
    tests = ROOT / 'tests'
    return {
        path.relative_to(ROOT).as_posix(): path
        for path in sorted(tests.rglob('test_*.py'))
        if path.is_file() and not any(
            name in NON_SUITE_DIRECTORIES or name.startswith('.')
            for name in path.relative_to(tests).parts[:-1])
    }


def split_selection(name: str) -> tuple[Path, str]:
    source, separator, node = name.partition('::')
    if separator and (not node or any(char in node for char in '\0\r\n')):
        raise ValueError(f'invalid pytest node selector: {name!r}')
    return Path(source), separator + node


def select_suites(discovered: dict[str, Path], requested: list[str]) -> dict[str, Path]:
    selected = {name: path for name, path in discovered.items() if name not in EXCLUDED}
    if not requested:
        return selected
    resolved: dict[str, set[str]] = {}
    for name in requested:
        path, node = split_selection(name)
        key = path.as_posix()
        if key not in selected and len(path.parts) == 1:
            # Check every discovered suite, including excluded ones. Never
            # silently resolve an ambiguous basename by filtering prerequisites.
            matches = [suite for suite, source in discovered.items() if source.name == key]
            if len(matches) > 1:
                raise ValueError(f'ambiguous suite {name!r}: ' + ', '.join(matches))
            if len(matches) == 1:
                key = matches[0]
        if key not in selected:
            raise ValueError('unknown or nonportable suite: ' + name)
        resolved.setdefault(key, set()).add(node)
    for key, nodes in resolved.items():
        if '' in nodes and len(nodes) > 1:
            raise ValueError('cannot combine a whole suite with its node selectors: ' + key)
    return {name + node: path for name, path in selected.items()
            for node in sorted(resolved.get(name, ()))}


def redact(text: str, output: Path, elf: Path) -> str:
    if elf.is_absolute():
        text = text.replace(str(elf), '<elf>')
    text = text.replace(str(output) + '/', '<output>/').replace(str(output), '<output>')
    text = text.replace(str(ROOT) + '/', '<repo>/').replace(str(ROOT), '<repo>')
    text = ABSOLUTE_LOCATION.sub(r'\g<indent><path>', text)
    return ABSOLUTE_PATH.sub(lambda m: (m['quote'] or '') + '<path>' + (m['quote'] or ''), text)


def bounded(text: str, limit: int) -> str:
    if len(text) <= limit:
        return text
    head = limit // 2
    return text[:head] + TRUNCATED + text[-(limit - head - len(TRUNCATED)):]


def run_command(command: list[str], env: dict, timeout: int, log: Path,
                output: Path, elf: Path, *, cwd: Path | None = None) -> tuple[int | None, str]:
    """Drain merged output with fixed memory; timeout stops the Linux process group."""
    head = bytearray()
    tail = bytearray()
    seen = 0
    half = LOG_LIMIT // 2
    code = None
    deadline = time.monotonic() + timeout
    with subprocess.Popen(command, cwd=cwd, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, start_new_session=True) as process:
        assert process.stdout is not None
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                while True:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0 or not selector.select(remaining):
                        raise subprocess.TimeoutExpired(command, timeout)
                    chunk = os.read(process.stdout.fileno(), 8192)
                    if not chunk:
                        break
                    seen += len(chunk)
                    take = min(len(chunk), half - len(head))
                    head.extend(chunk[:take])
                    tail.extend(chunk[take:])
                    if len(tail) > half:
                        del tail[:-half]
            code = process.wait(timeout=max(0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            pass
        finally:
            if code is None:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
    # Drop partial lines at truncation edges: a private path can straddle a cut.
    if seen > LOG_LIMIT:
        left = bytes(head).rpartition(b'\n')[0]
        right = bytes(tail).partition(b'\n')[2]
        data = left + TRUNCATED.encode() + right
    else:
        data = head + tail
    text = bounded(redact(data.decode('utf-8', errors='replace'), output, elf), LOG_LIMIT)
    log.write_text(text, encoding='utf-8')
    return code, bounded(text.strip(), EXCERPT_LIMIT)


def digest(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def summary(xml: Path, output: Path, elf: Path) -> dict:
    root = ET.parse(xml).getroot()
    if root.tag not in ('testsuites', 'testsuite'):
        raise ValueError('unexpected JUnit root element')
    cases = root.findall('.//testcase')
    clean = lambda text, limit: bounded(redact(text, output, elf), limit)
    diagnostics = []
    for case in cases:
        for detail in case:
            if detail.tag not in ('failure', 'error'):
                continue
            diagnostic = {
                'class': clean(case.get('classname', ''), 256), 'name': clean(case.get('name', ''), 512),
                'kind': detail.tag,
                'snippet': clean('\n'.join(filter(None, (detail.get('message'), detail.text))), 1024),
            }
            for stream, tag in (('stdout', 'system-out'), ('stderr', 'system-err')):
                lines = (case.findtext(tag) or '').splitlines()
                captured = '\n'.join(lines[1:]).strip()  # pytest prepends a capture heading
                if captured:
                    diagnostic[stream + '_excerpt'] = clean(captured, 1024)
            diagnostics.append(diagnostic)
    return {'tests': len(cases), 'failures': len(root.findall('.//failure')),
            'errors': len(root.findall('.//error')), 'skipped': len(root.findall('.//skipped')),
            'skip_reasons': sorted({clean(node.get('message', ''), 512) for node in root.findall('.//skipped')}),
            'case_diagnostics': diagnostics}


def environment(directory: Path, compiler: str) -> dict:
    # Disabling entry-point autoload alone does not disable PYTEST_PLUGINS.
    # The runner, not the invoking shell, owns collection and fixture scratch.
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('AGENT_', 'AT1_', 'PS2_', 'PYTEST_'))
           and k not in ('WINDOWS_CXX', 'PYTHONOPTIMIZE')}
    for name, variable in (('run', 'AGENT_RUN_DIR'), ('out', 'AGENT_OUT_DIR'),
                           ('obj', 'AGENT_OBJ_DIR'), ('tmp', 'TMPDIR')):
        target = directory / name
        target.mkdir(parents=True)
        env[variable] = str(target)
    env.update(TMP=env['TMPDIR'], TEMP=env['TMPDIR'], CXX=compiler,
               PYTHONDONTWRITEBYTECODE='1', PYTEST_DISABLE_PLUGIN_AUTOLOAD='1',
               AT1_RUNTIME=str(RUNTIME), AT1_RUNTIME_ROOT=str(RUNTIME),
               AT1_RUNTIME_INCLUDE=str(RUNTIME / 'runtime/include'),
               PS2_RUNTIME_PORT=str(RUNTIME), PS2_RUNTIME_SOURCE=str(RUNTIME))
    return env


def aot_compile_options() -> list[str]:
    return ['-std=c++20', '-O2', '-I' + str(RUNTIME / 'core/runtime/include')]


def aot_dependencies(makefile: str) -> set[Path]:
    """Read compiler Make dependencies, including escaped spaces in SOURCE paths."""
    dependencies = set()
    for rule in makefile.replace('\\\n', '').splitlines():
        target, separator, names = rule.partition(':')
        if not separator or not target:
            raise ValueError('invalid translator compiler dependency rule')
        # Compiler depfiles escape Make separators; quotes are literal filename
        # characters, so a shell lexer would corrupt paths such as O'Neil.
        for name in re.findall(r'(?:\\.|[^\s])+', names):
            name = re.sub(r'\\([\\ \t#])', r'\1', name).replace('$$', '$')
            path = Path(name).resolve(strict=True)
            if not path.is_relative_to(ROOT.resolve()) or not path.is_file():
                raise ValueError('translator dependency outside the project: ' + str(path))
            dependencies.add(path)
    return dependencies


def aot_source_files(compiler: str) -> tuple[list[Path], list[Path]]:
    """Bind only sources actually included by the translator sources."""
    sources = [RUNTIME / 'core/recomp' / name for name in
               ('codegen.cpp', 'main.cpp', 'r5900.cpp', 'elf.cpp', 'analysis.cpp')]
    scanned = subprocess.run([compiler, *aot_compile_options(), '-MM', '-MT', 'aot', *map(str, sources)],
                             cwd=ROOT, capture_output=True, text=True, timeout=120, check=True)
    dependencies = aot_dependencies(scanned.stdout)
    if not set(sources) <= dependencies:
        raise ValueError('incomplete translator compiler dependency inventory')
    return sources, sorted(dependencies)


def generate_aot(directory: Path, compiler: str, elf: Path, *, build_jobs: int = 1) -> dict:
    """Build the standalone translator; this does not relax runtime Clang requirements."""
    directory.mkdir()
    sys.path.insert(0, str(ROOT / 'tools'))
    from build_windows import bootstrap_entries, retail_aot_args
    from game_source_bindings import load_profile
    from native_plan import verify_raw
    source = elf.read_bytes()
    load_profile().validate(source)
    seeds = bootstrap_entries(elf)
    binary, generated = directory / 'eerecomp', directory / 'generated-raw'
    generated.mkdir()
    entries = generated / 'bootstrap-entries.txt'
    # Use the production discovery and serialization order. Omitting .init and
    # .fini changes reachable code and direct-entry IDs in other EE units.
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    sources, bound = aot_source_files(compiler)
    receipt = {'scope': 'Production-seeded retail EE translation and complete raw source proof; no runtime/game execution.',
               'elf_sha256': hashlib.sha256(source).hexdigest(),
               'compiler_sha256': digest(Path(compiler)),
               'compile_options': aot_compile_options(),
               'sources': {str(p.relative_to(ROOT)): digest(p) for p in sorted(bound)},
               'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
               'bootstrap_entries_file': {'path': str(entries), 'sha256': digest(entries)},
               'commands': [], 'steps': [], 'status': 'started'}
    cxx = [compiler, *aot_compile_options()]
    env = environment(directory, compiler)
    objects = [directory / 'obj' / (source.stem + '.o') for source in sources]
    dependencies = [obj.with_suffix('.d') for obj in objects]
    compile_commands = [[*cxx, '-MMD', '-MF', str(dep), '-MT', 'aot', '-c', str(source), '-o', str(obj)]
                        for source, obj, dep in zip(sources, objects, dependencies)]
    build_command = [compiler, *map(str, objects), '-o', str(binary)]
    commands = [build_command, [str(binary), str(elf), '--entries', str(entries),
                               *retail_aot_args(receipt['elf_sha256']), '--out', str(generated)]]
    try:
        receipt['compile_commands'] = compile_commands

        def compile_one(item):
            source, command = item
            log = directory / ('compile-' + source.stem + '.log')
            code, excerpt = run_command(command, env, 300, log, directory.parent, elf)
            step = {'phase': log.stem, 'returncode': code,
                    'log': log.relative_to(directory.parent).as_posix()}
            if code != 0:
                step['output_excerpt'] = excerpt
            return step

        with ThreadPoolExecutor(max_workers=min(build_jobs, len(sources))) as pool:
            compiled = list(pool.map(compile_one, zip(sources, compile_commands)))
        receipt['steps'].extend(compiled)
        if any(step['returncode'] != 0 for step in compiled):
            raise RuntimeError('translator object compilation failed; see compile step diagnostics')
        actual_dependencies = set().union(*(aot_dependencies(path.read_text()) for path in dependencies))
        if actual_dependencies != set(bound):
            raise RuntimeError('translator compiler dependency closure changed during generation')
        for command, name in zip(commands, ('build.log', 'generate.log')):
            receipt['commands'].append(command)
            log = directory / name
            step = {'phase': log.stem, 'returncode': None}
            receipt['steps'].append(step)
            code, excerpt = run_command(command, env, 300, log, directory.parent, elf)
            step.update(returncode=code, log=log.relative_to(directory.parent).as_posix())
            if code is None:
                step.update(timeout_seconds=300, output_excerpt=excerpt)
                raise subprocess.TimeoutExpired(command, 300)
            if code or name == 'generate.log':
                step['output_excerpt'] = excerpt
            if code:
                raise subprocess.CalledProcessError(code, command)
        if digest(elf) != receipt['elf_sha256'] or any(digest(ROOT / p) != value for p, value in receipt['sources'].items()):
            raise RuntimeError('translator sources or ELF changed during generation')
        if digest(entries) != receipt['bootstrap_entries_file']['sha256']:
            raise RuntimeError('bootstrap entries changed during generation')
        if (not list(generated.glob('unit_*.cpp')) or
                not (generated / 'table.cpp').is_file() or not (generated / 'units.hpp').is_file()):
            raise RuntimeError('translator did not produce units and registry')
        files = {p.name: p.read_bytes() for p in sorted(generated.iterdir()) if p.is_file()}
        from aot_stage import file_hashes, write_raw_translation_receipt
        receipt.update(eerecomp_sha256=digest(binary),
                       generated_cpp_count=len(list(generated.glob('*.cpp'))),
                       generated_sha256=file_hashes(files))
        raw_inputs = {'translator': digest(binary), 'elf': receipt['elf_sha256'],
                                 'entries': digest(entries), 'flags': list(retail_aot_args(receipt['elf_sha256'])),
                                 'compiler': receipt['compiler_sha256'], 'sources': receipt['sources'],
                                 'compile_options': receipt['compile_options']}
        raw_record = write_raw_translation_receipt(generated, raw_inputs)
        if raw_record['files'] != receipt['generated_sha256']:
            raise RuntimeError('raw translation changed during admission')
        receipt.update(status='passed', raw_source_proof=verify_raw(files, raw_record, elf, binary, entries))

    except Exception as error:
        receipt.update(status='failed', error=str(error))
    (directory / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return receipt


def validate_prepared_aot(directory: Path, compiler: str, elf: Path) -> dict:
    """Revalidate a same-workflow translation against this checkout and compiler."""
    directory = directory.resolve(strict=True)
    receipt = json.loads((directory / 'receipt.json').read_text())
    _, bound = aot_source_files(compiler)
    expected_sources = {str(p.relative_to(ROOT)): digest(p) for p in sorted(bound)}
    if (receipt.get('status') != 'passed' or receipt.get('sources') != expected_sources
            or receipt.get('elf_sha256') != digest(elf)
            or receipt.get('compiler_sha256') != digest(Path(compiler))
            or receipt.get('compile_options') != aot_compile_options()
            or receipt.get('eerecomp_sha256') != digest(directory / 'eerecomp')):
        raise ValueError('prepared AOT source/compiler/ELF binding drift')
    generated = directory / 'generated-raw'
    sys.path.insert(0, str(ROOT / 'tools'))
    from build_windows import bootstrap_entries, retail_aot_args
    seeds = bootstrap_entries(elf)
    entries = generated / 'bootstrap-entries.txt'
    expected_entries = ''.join(f'{value:x}\n' for value in seeds.values())
    if (receipt.get('bootstrap_entries') != {name: hex(value) for name, value in seeds.items()}
            or entries.read_text() != expected_entries):
        raise ValueError('prepared AOT bootstrap binding drift')
    command = [str(directory / 'eerecomp'), str(elf), '--entries', str(entries),
               *retail_aot_args(receipt['elf_sha256']), '--out', str(generated)]
    if receipt['commands'][1] != command:
        raise ValueError('prepared AOT command/path drift')
    from aot_stage import RAW_RECEIPT, load_binding
    files = {p.name: p.read_bytes() for p in generated.iterdir() if p.is_file() and p.name != RAW_RECEIPT}
    if {name: hashlib.sha256(data).hexdigest() for name, data in files.items()} != receipt['generated_sha256']:
        raise ValueError('prepared AOT generated bytes/inventory drift')
    raw_record = load_binding(generated / RAW_RECEIPT)
    if (raw_record.get('format') != 'at1-raw-ee-translation-v1' or
            raw_record.get('files') != receipt['generated_sha256'] or
            raw_record.get('inputs') != {'translator': receipt['eerecomp_sha256'],
                'elf': receipt['elf_sha256'], 'entries': digest(entries),
                'flags': list(retail_aot_args(receipt['elf_sha256'])),
                'compiler': receipt['compiler_sha256'], 'sources': receipt['sources'],
                'compile_options': receipt['compile_options']}):
        raise ValueError('prepared AOT raw producer provenance drift')
    from native_plan import verify_raw
    # A rehashed counterfeit cannot become an independent oracle. Replay the
    # bound producer and compare every generated byte at the common boundary.
    return {**receipt, 'raw_source_proof': verify_raw(files, raw_record, elf, directory / 'eerecomp', entries)}


def parse_shard(value: str) -> tuple[int, int]:
    try:
        index, count = map(int, value.split('/'))
        if count < 2 or not 1 <= index <= count:
            raise ValueError
        return index, count
    except ValueError:
        raise argparse.ArgumentTypeError('expected INDEX/COUNT, 1 <= INDEX <= COUNT, COUNT >= 2')


def pytest_shard(value: str, args: list[str]) -> int:
    # Each worker collects the same module. Partition its collected node IDs
    # without sharing mutable fixtures or relying on name-based -k expressions.
    import pytest
    index, count = parse_shard(value)

    class Shard:
        @pytest.hookimpl(trylast=True)
        def pytest_collection_modifyitems(self, config, items):
            selected = items[index - 1::count]
            deselected = [item for position, item in enumerate(items)
                          if position % count != index - 1]
            if not selected:
                raise pytest.UsageError(f'empty case shard {value}')
            items[:] = selected
            config.hook.pytest_deselected(items=deselected)

    return pytest.main(args, plugins=[Shard()])


def run_suite(path: Path, output: Path, compiler: str, aot: dict, elf: Path, *,
              private_stage: bool = False, case_shard: tuple[int, int] | None = None,
              aot_dir: Path | None = None, node: str = '') -> dict:
    relative = path.relative_to(ROOT).as_posix()
    name = relative + node
    # Mirror the source path, including .py: same-named suites in different
    # directories must never share scratch, even during parallel execution.
    directory = output / relative
    if node:
        # Parameter IDs may contain path separators. Keep the exact selector
        # in the command/receipt but never use it as a filesystem component.
        directory /= 'node-' + hashlib.sha256(os.fsencode(node)).hexdigest()
    log = directory / 'pytest.log'
    xml = directory / 'results.xml'
    command = [sys.executable, '-B', '-u']
    # This driver sets its own pytest options. Keep the checkout's node
    # IDs and conftests, not configuration from a containing workspace.
    if case_shard:
        command += ['-c', 'import sys; sys.path.insert(0, "tests"); '
                    'from run_portable import pytest_shard; '
                    'raise SystemExit(pytest_shard(sys.argv[1], sys.argv[2:]))',
                    f'{case_shard[0]}/{case_shard[1]}']
    else:
        command += ['-m', 'pytest']
    command += ['-q', '-rs', '-p', 'no:cacheprovider',
                '-c', os.devnull, '--rootdir=.', '--confcutdir=.',
                '-o', 'junit_logging=out-err', '-o', 'junit_log_passing_tests=false',
                name, '--junitxml=' + str(xml)]
    model_timing = relative == 'tests/rendering/geometry/test_native_model_visibility.py'
    if model_timing:
        command.append('--capture=tee-sys')
    entry = {'suite': name, 'driver': 'pytest', 'command': [Path(sys.executable).name,
             *(redact(arg, output, elf) for arg in command[1:])],
             'status': 'failed', 'returncode': None}
    if case_shard:
        entry['case_shard'] = f'{case_shard[0]}/{case_shard[1]}'
    try:
        env = environment(directory, compiler)
        if aot.get('status') == 'passed':
            aot_dir = aot_dir or output / 'aot'
            env.update(AT1_ELF=str(elf), AT1_GENERATED=str(aot_dir / 'generated-raw'),
                       AT1_TRANSLATOR=str(aot_dir / 'eerecomp'),
                       AT1_ENTRIES=str(aot_dir / 'generated-raw/bootstrap-entries.txt'),
                       # Generated raw units are read-only. Some suites build a
                       # derived text stage; do not let concurrent writers share it.
                       AT1_PORTABLE_TEXT_STAGE=str(directory / 'text-stage' if private_stage
                                                   else output / 'aot/text-stage'),
                       AT1_AOT_RECEIPT=str(aot_dir / 'receipt.json'),
                       AT1_SYSTEM_MENU_GENERATED=str(aot_dir / 'generated-raw'))
        code, excerpt = run_command(command, env, SUITE_TIMEOUT, log, output, elf, cwd=ROOT)
        entry.update(returncode=code, log=log.relative_to(output).as_posix())
        if model_timing:
            timings = re.findall(r'AT1_FIXTURE_TIMING ([a-zA-Z0-9_.-]+) ([0-9]+\.[0-9]+)s', log.read_text())
            entry['fixture_timings_seconds'] = [{'phase': label, 'seconds': float(value)}
                                                for label, value in timings]
            for label, value in timings:
                print(f'AT1_FIXTURE_TIMING {label} {value}s', flush=True)
    except OSError as error:
        entry.update(failure_reason='runner_io', error=bounded(redact(str(error), output, elf), EXCERPT_LIMIT))
        return entry
    if code is None:
        entry.update(failure_reason='timeout', timeout_seconds=SUITE_TIMEOUT)
    else:
        try:
            entry.update(summary(xml, output, elf), junit_status='parsed')
        except FileNotFoundError:
            entry['junit_status'] = 'missing'
        except (OSError, ET.ParseError, ValueError) as error:
            entry.update(junit_status='invalid', error=bounded(redact(str(error), output, elf), EXCERPT_LIMIT))
        if xml.is_file():
            entry['junit'] = xml.relative_to(output).as_posix()
        if code == 5:
            entry['failure_reason'] = 'no_tests_collected'
        elif code:
            entry['failure_reason'] = 'pytest_exit'
        elif entry['junit_status'] != 'parsed':
            entry['failure_reason'] = entry['junit_status'] + '_junit'
        elif not entry['tests']:
            entry['failure_reason'] = 'no_tests_collected'
        elif entry['failures'] or entry['errors']:
            entry['failure_reason'] = 'failed_test_cases'
        else:
            entry['status'] = 'skipped' if entry['skipped'] == entry['tests'] else 'passed'
    if entry['status'] == 'failed':
        entry['output_excerpt'] = excerpt
    return entry


def save_summary(output: Path, report: dict) -> None:
    # Keep a valid last checkpoint if an interruption occurs during a write.
    pending = output / 'summary.json.tmp'
    pending.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    pending.replace(output / 'summary.json')


def redact_aot(value, output: Path, elf: Path):
    # The local receipt still binds exact paths for AOT consumers. Retained
    # summary data must not depend on those paths or disclose them.
    if isinstance(value, str):
        return redact(value, output, elf)
    if isinstance(value, dict):
        return {redact(key, output, elf): redact_aot(child, output, elf) for key, child in value.items()}
    if isinstance(value, list):
        return [redact_aot(child, output, elf) for child in value]
    return value


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, help='new directory for logs/receipts; default is a fresh temporary directory')
    parser.add_argument('--compiler', help='host C++20 compiler executable (default: clang++ or g++)')
    parser.add_argument('--suite', action='append', default=[], help='run an included repo-relative suite or pytest node ID (unique basename also accepted); may repeat')
    parser.add_argument('--jobs', type=int, choices=range(1, 9), default=1,
                        help='maximum concurrent suites (default: 1)')
    parser.add_argument('--case-shard', type=parse_shard,
                        help='partition collected cases of one explicitly selected pytest suite (INDEX/COUNT)')
    aot_mode = parser.add_mutually_exclusive_group()
    aot_mode.add_argument('--aot', action='store_true', help='also build the EE translator and regenerate from the exact retail ELF')
    aot_mode.add_argument('--prepare-aot', action='store_true', help='generate and validate AOT only (same-workflow handoff)')
    aot_mode.add_argument('--prepared-aot', type=Path, help='validate and consume AOT prepared by this workflow')
    parser.add_argument('--elf', type=Path, default=ROOT / 'game-data/boot.elf')
    parser.add_argument('--list', action='store_true', help='print selection and exclusions without running anything')
    args = parser.parse_args()
    if args.prepare_aot and (args.suite or args.case_shard or args.list):
        parser.error('--prepare-aot does not select or run test suites')
    discovered = discover_suites()
    try:
        selected = {} if args.prepare_aot else select_suites(discovered, args.suite)
    except ValueError as error:
        parser.error(str(error))
    if args.case_shard and (len(selected) != 1 or not args.suite):
        parser.error('--case-shard requires exactly one explicitly selected pytest suite')
    report = {'scope': 'Portable CPU, source bindings and build/export fixtures; no full game/GPU/Windows acceptance.',
              'selected': list(selected), 'excluded_suites': {n: EXCLUDED[n] for n in discovered if n in EXCLUDED},
              'drivers': dict.fromkeys(selected, 'pytest'),
              'deselected_tests': {}, 'suites': [], 'status': 'started'}
    if args.case_shard:
        report['case_shard'] = f'{args.case_shard[0]}/{args.case_shard[1]}'
    if args.list:
        print(json.dumps(report, indent=2))
        return 0
    if not selected and not args.prepare_aot:
        parser.error('no portable suites selected')
    compiler = shutil.which(args.compiler) if args.compiler else shutil.which('clang++') or shutil.which('g++')
    if not compiler or (not args.prepare_aot and importlib.util.find_spec('pytest') is None):
        parser.error('a host C++20 compiler and pytest are required; see docs/testing/portable-validation.md')
    output = args.output.resolve() if args.output else Path(tempfile.mkdtemp(prefix='at1-portable-'))
    if args.output:
        output.mkdir(parents=True, exist_ok=False)
    report['output'], report['compiler'] = '.', Path(compiler).name
    save_summary(output, report)
    started = time.monotonic()
    # Generate once before tests which compare native consumers and composed
    # hooks with production-seeded AOT. Failed generation remains a failure;
    # independent CPU suites can still provide their own results.
    elf = args.elf.absolute()
    aot_dir = args.prepared_aot.resolve() if args.prepared_aot else output / 'aot'
    if args.aot or args.prepare_aot or args.prepared_aot:
        aot_report: dict = {}
        try:
            elf = elf.resolve(strict=True)
            receipt = (validate_prepared_aot(aot_dir, compiler, elf) if args.prepared_aot
                       else generate_aot(aot_dir, compiler, elf,
                                         build_jobs=args.jobs))
            aot_report.update(redact_aot(receipt, output, elf))
        except Exception as error:
            aot_report.update(status='failed', error=bounded(
                redact(f'{type(error).__name__}: {error}', output, elf), EXCERPT_LIMIT))
        report['aot'] = aot_report
        print('aot: ' + aot_report['status'], flush=True)
        save_summary(output, report)
        if args.prepare_aot or (args.prepared_aot and aot_report['status'] != 'passed'):
            report['status'] = aot_report['status']
            report['elapsed_seconds'] = round(time.monotonic() - started, 3)
            save_summary(output, report)
            return 0 if report['status'] == 'passed' else 1
    def timed_suite(name: str, path: Path) -> dict:
        began = time.monotonic()
        entry = run_suite(path, output, compiler, report.get('aot', {}), elf,
                          private_stage=args.jobs > 1, case_shard=args.case_shard, aot_dir=aot_dir,
                          node=split_selection(name)[1])
        entry['elapsed_seconds'] = round(time.monotonic() - began, 3)
        return entry

    completed: dict[str, dict] = {}

    def record(entry: dict) -> None:
        name = entry['suite']
        completed[name] = entry
        # The coordinator owns checkpoints. Keep the report order stable even
        # if workers finish in a different order or CI interrupts the run.
        report['suites'] = [completed[name] for name in selected if name in completed]
        save_summary(output, report)
        detail = entry.get('failure_reason') or f"{entry['tests']} tests, {entry['skipped']} skipped"
        print(f"{name}: {entry['status']} ({detail})", flush=True)

    # Explicit suite order lets CI start long witnesses first. The summary
    # remains canonical and independent of scheduling/completion order.
    requested_order = {path.as_posix() + node: i for i, name in enumerate(args.suite)
                       for path, node in (split_selection(name),)}
    def priority(item):
        name, path = item
        return requested_order.get(name, requested_order.get(path.name + split_selection(name)[1],
                                                              len(requested_order)))
    schedule = sorted(selected.items(), key=priority)
    if args.jobs == 1:
        for name, path in schedule:
            record(timed_suite(name, path))
    else:
        with ThreadPoolExecutor(max_workers=min(args.jobs, len(selected))) as pool:
            futures = [pool.submit(timed_suite, name, path) for name, path in schedule]
            for task in as_completed(futures):
                record(task.result())
    report['totals'] = {key: sum(s.get(key, 0) for s in report['suites'])
                        for key in ('tests', 'failures', 'errors', 'skipped')}
    report['totals']['passed'] = report['totals']['tests'] - sum(
        report['totals'][key] for key in ('failures', 'errors', 'skipped'))
    report['standalone_totals'] = {'passed': 0, 'failed': 0}
    report['status'] = 'passed' if all(s['status'] in ('passed', 'skipped') for s in report['suites']) and report.get('aot', {}).get('status', 'passed') == 'passed' else 'failed'
    report['elapsed_seconds'] = round(time.monotonic() - started, 3)
    save_summary(output, report)
    print(f"{report['status']}: {'summary.json in --output' if args.output else str(output / 'summary.json')}")
    return 0 if report['status'] == 'passed' else 1


if __name__ == '__main__':
    raise SystemExit(main())
