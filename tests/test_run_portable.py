"""Exercise the portable CLI against small throwaway checkouts; no game inputs."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

import run_portable


@pytest.fixture
def portable(tmp_path):
    repo = tmp_path / 'private checkout'
    tests = repo / 'tests'
    tests.mkdir(parents=True)
    runner = tests / 'run_portable.py'
    shutil.copyfile(Path(run_portable.__file__), runner)
    output = tmp_path / 'private output'
    env = dict(os.environ, AT1_SYSTEM_MENU_GENERATED='/private/ambient-units',
               PYTHONOPTIMIZE='2', PYTEST_ADDOPTS='--collect-only',
               PYTEST_DISABLE_PLUGIN_AUTOLOAD='1')

    def run(files, *args, extra_env=None):
        for name, source in files.items():
            path = tests / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(source)
        result = subprocess.run([sys.executable, '-B', str(runner), '--compiler', 'true',
                                 '--output', str(output), *args], cwd=tmp_path, env=env | (extra_env or {}),
                                text=True, capture_output=True, timeout=20)
        return result, output

    return run


def test_ambient_pytest_cannot_skip_failures_or_redirect_scratch(portable, tmp_path):
    foreign = tmp_path / 'foreign temp'
    foreign.mkdir()
    # The checkout may be nested in another Python project. Neither its ini
    # nor its conftest belongs to this run, but in-tree fixtures must work.
    (tmp_path / 'pytest.ini').write_text('[pytest]\naddopts = -k test_scratch\n')
    (tmp_path / 'conftest.py').write_text("raise RuntimeError('outside checkout')\n")
    result, output = portable({
        '__init__.py': '',
        'conftest.py': '''import pytest
@pytest.fixture
def local_scratch(tmp_path):
    return tmp_path
''',
        'ambient_plugin.py': '''import pytest
def pytest_collection_modifyitems(items):
    for item in items:
        item.add_marker(pytest.mark.skip(reason='ambient skip'))
''',
        'test_isolation.py': '''import os
from pathlib import Path

def test_scratch(local_scratch):
    tmp = Path(os.environ['TMPDIR'])
    assert local_scratch.is_relative_to(tmp)
    assert Path(os.environ['TMP']) == Path(os.environ['TEMP']) == tmp

def test_real_failure():
    assert False, 'failure must reach summary'
''',
    }, extra_env={'PYTEST_PLUGINS': 'tests.ambient_plugin', 'PYTEST_DEBUG_TEMPROOT': str(foreign),
                  'TMP': str(foreign), 'TEMP': str(foreign)})
    data = json.loads((output / 'summary.json').read_text())
    assert result.returncode == 1, data
    assert data['totals'] == {'tests': 2, 'passed': 1, 'failures': 1, 'errors': 0, 'skipped': 0}
    (failure,) = data['suites'][0]['case_diagnostics']
    assert failure['name'] == 'test_real_failure' and 'failure must reach summary' in failure['snippet']
    assert not list(foreign.iterdir())


def test_zero_collected_cases_fail_without_calling_module_main(portable):
    filename = 'test_empty.py'
    result, output = portable({filename: "def main(): raise AssertionError('unexpected main')"})
    assert result.returncode == 1
    report = json.loads((output / 'summary.json').read_text())
    (entry,) = report['suites']
    assert entry['failure_reason'] == 'no_tests_collected'
    assert report['totals']['tests'] == 0


def test_failed_cases_preserve_bounded_diagnostics(portable):
    result, output = portable({
        'test_sample.py': '''import pytest
import sys

def test_success():
    assert True

@pytest.mark.skip(reason="fixture not provided")
def test_skipped():
    pass

def test_failure():
    print('/srv/SDK private-user/private.hpp:9:4: error: missing builtin', file=sys.stderr)
    raise ValueError("broken invariant /srv/private-user/secret.raw")

@pytest.fixture
def broken():
    raise RuntimeError('setup exploded')

def test_setup(broken):
    pass
''',
    }, '--suite', 'test_sample.py')
    assert result.returncode == 1, result.stderr
    raw = (output / 'summary.json').read_text()
    data = json.loads(raw)
    (module,) = data['suites']
    assert 'private-user' not in raw and 'private checkout' not in raw and 'private output' not in raw
    assert not Path(module['log']).is_absolute()
    log = output / module['log']
    assert log.stat().st_size < 20000 and 'private-user' not in log.read_text()
    assert (module['status'], module['returncode']) == ('failed', 1)
    assert module['skip_reasons'] == ['fixture not provided']
    assert module['junit'] == 'tests/test_sample.py/results.xml'
    assert data['totals'] == {'tests': 4, 'failures': 1, 'errors': 1, 'skipped': 1, 'passed': 1}
    failure, error = module['case_diagnostics']
    assert failure['name'] == 'test_failure' and 'broken invariant' in failure['snippet']
    assert '<path>:9:4: error: missing builtin' in failure['stderr_excerpt']
    assert error['name'] == 'test_setup' and 'setup exploded' in error['snippet']


@pytest.mark.parametrize('code', [0, 9])
def test_missing_junit_is_never_a_pass(portable, code):
    filename = 'test_process_exit.py'
    result, output = portable({filename: f'import os\nos._exit({code})\n'},
                              '--suite', filename)
    assert result.returncode == 1, result.stderr
    (entry,) = json.loads((output / 'summary.json').read_text())['suites']
    assert (entry['status'], entry['returncode'], entry['junit_status']) == ('failed', code, 'missing')
    assert 'tests' not in entry
    assert entry['output_excerpt'] == ''


def test_missing_aot_fails_the_run_even_when_source_tests_pass(portable):
    result, output = portable({'test_example.py': 'def test_ok(): pass'},
                              '--aot', '--elf', '/private/not-supplied/boot.elf')
    assert result.returncode == 1, result.stderr
    raw = (output / 'summary.json').read_text()
    data = json.loads(raw)
    assert data['aot']['status'] == 'failed' and 'FileNotFoundError' in data['aot']['error']
    assert 'not-supplied' not in raw
    assert data['suites'][0]['status'] == 'passed'


def test_collection_error_content_is_not_replaced_by_pytest_exit(portable):
    filename = 'test_collect_error.py'
    result, output = portable({filename: 'raise RuntimeError("cannot import required fixture")'},
                              '--suite', filename)
    assert result.returncode == 1, result.stderr
    (entry,) = json.loads((output / 'summary.json').read_text())['suites']
    assert (entry['status'], entry['returncode'], entry['errors']) == ('failed', 2, 1)
    assert 'cannot import required fixture' in entry['case_diagnostics'][0]['snippet']


def test_existing_pytest_skip_stays_a_skip(portable):
    filename = 'test_opt_in.py'
    result, output = portable({filename: 'import pytest\ndef test_opt_in(): pytest.skip("explicit opt-in")\n'},
                              '--suite', filename)
    assert result.returncode == 0, result.stderr
    (entry,) = json.loads((output / 'summary.json').read_text())['suites']
    assert (entry['status'], entry['tests'], entry['skipped']) == ('skipped', 1, 1)
    assert entry['skip_reasons'] == ['explicit opt-in']


def test_timeout_keeps_output_without_inventing_exit_code(tmp_path, monkeypatch):
    tests = tmp_path / 'tests'
    tests.mkdir()
    path = tests / 'test_timeout.py'
    path.write_text('import sys, time\ndef test_slow():\n    print("reached fixture", file=sys.__stderr__, flush=True)\n    time.sleep(20)\n')
    monkeypatch.setattr(run_portable, 'ROOT', tmp_path)
    monkeypatch.setattr(run_portable, 'SUITE_TIMEOUT', 1)
    output = tmp_path / 'output'
    output.mkdir()
    entry = run_portable.run_suite(path, output, '/bin/true', {}, tmp_path / 'elf')
    assert entry['status'] == 'failed'
    assert entry['returncode'] is None and entry['failure_reason'] == 'timeout'
    assert entry['timeout_seconds'] == 1 and 'tests' not in entry
    assert (output / entry['log']).is_file()



def test_recursive_discovery_runs_same_named_suites_in_isolation(portable):
    case = """def test_suite():
    from pathlib import Path
    import os
    scratch = Path(os.environ['AGENT_RUN_DIR'])
    assert not list(scratch.iterdir())
    (scratch / 'ran').write_text(__file__)
"""
    result, output = portable({
        'test_shared.py': case,
        'rendering/geometry/test_shared.py': case,
        'rendering/geometry/test_unique.py': case,
        'fixtures/test_not_a_suite.py': 'raise AssertionError("fixture collected")',
        'rendering/vendor/test_not_a_suite.py': 'raise AssertionError("vendor collected")',
        'test_port_launcher.py': 'raise AssertionError("excluded collected")',
    }, '--jobs', '3')
    assert result.returncode == 0, result.stderr
    data = json.loads((output / 'summary.json').read_text())
    expected = ['tests/rendering/geometry/test_shared.py',
                'tests/rendering/geometry/test_unique.py', 'tests/test_shared.py']
    assert data['selected'] == expected
    assert set(data['excluded_suites']) == {'tests/test_port_launcher.py'}
    assert data['totals'] == {'tests': 3, 'passed': 3, 'failures': 0, 'errors': 0, 'skipped': 0}
    assert [entry['suite'] for entry in data['suites']] == expected
    for suite, entry in zip(expected, data['suites']):
        assert entry['junit'] == f'{suite}/results.xml'
        assert (output / entry['log']).is_file()
        assert (output / suite / 'run/ran').read_text().endswith(suite)


def test_list_and_unique_basename_select_nested_suite(portable):
    case = 'def test_visible(): assert True'
    result, _ = portable({
        'rendering/geometry/test_nested.py': case,
        'test_unrequested.py': case,
        'input/test_example.py': case,
        'rendering/geometry/test_example.py': case,
    }, '--list', '--suite', 'test_nested.py',
       '--suite', 'tests/rendering/geometry/test_example.py')
    assert result.returncode == 0, result.stderr
    selection = json.loads(result.stdout)
    expected = ['tests/rendering/geometry/test_example.py',
                'tests/rendering/geometry/test_nested.py']
    assert selection['selected'] == expected
    assert selection['drivers'] == dict.fromkeys(expected, 'pytest')


@pytest.mark.parametrize('name, reason', [
    ('test_same.py', 'ambiguous suite'),
    ('test_port_launcher.py', 'ambiguous suite'),  # exclusion must not hide ambiguity
    ('tests/test_port_launcher.py', 'unknown or nonportable suite'),
    ('not_the_owner/test_same.py', 'unknown or nonportable suite'),
    ('test_same.py::test_visible', 'ambiguous suite'),
    ('test_port_launcher.py::test_visible', 'ambiguous suite'),
    ('tests/test_port_launcher.py::test_visible', 'unknown or nonportable suite'),
    ('not_the_owner/test_same.py::test_visible', 'unknown or nonportable suite'),
])
def test_suite_selection_rejects_ambiguous_and_incorrect_paths(portable, name, reason):
    case = 'def test_visible(): assert True'
    result, _ = portable({
        'test_same.py': case,
        'rendering/geometry/test_same.py': case,
        'test_port_launcher.py': case,
        'rendering/geometry/test_port_launcher.py': case,
    }, '--list', '--suite', name)
    assert result.returncode == 2, result.stderr
    assert reason in result.stderr
    if reason == 'ambiguous suite':
        module = name.partition('::')[0]
        assert f'tests/{module}' in result.stderr
        assert f'tests/rendering/geometry/{module}' in result.stderr


def test_parallel_exact_nodes_share_no_scratch_or_receipts(portable):
    source = '''import os
from pathlib import Path
import pytest
@pytest.mark.parametrize('value', [1, 2], ids=['alpha/beta', 'other'])
def test_value(value):
    assert value == 1, 'unselected parameter ran'
    (Path(os.environ['AGENT_RUN_DIR']) / 'ran').write_text('value')

def test_skip():
    pytest.skip('explicit opt-in')

def test_unselected():
    assert False, 'unselected test ran'
'''
    module = 'tests/input/test_nodes.py'
    first = module + '::test_value[alpha/beta]'
    second = module + '::test_skip'
    result, output = portable({'input/test_nodes.py': source}, '--jobs', '2',
        '--suite', first, '--suite', 'test_nodes.py::test_skip', '--suite', second)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads((output / 'summary.json').read_text())
    assert report['selected'] == sorted([first, second])
    assert report['totals'] == {'tests': 2, 'passed': 1, 'failures': 0, 'errors': 0, 'skipped': 1}
    entries = {entry['suite']: entry for entry in report['suites']}
    assert set(entries) == {first, second}
    assert first in entries[first]['command'] and second in entries[second]['command']
    assert entries[first]['status'] == 'passed' and entries[second]['status'] == 'skipped'
    assert entries[second]['skip_reasons'] == ['explicit opt-in']
    paths = [output / entry['junit'] for entry in entries.values()]
    assert len(set(paths)) == 2 and all(path.is_file() for path in paths)
    assert all(path.parent.parent == output / module and path.parent.name.startswith('node-') for path in paths)
    import xml.etree.ElementTree as ET
    assert [case.get('name') for case in ET.parse(output / entries[first]['junit']).findall('.//testcase')] == ['test_value[alpha/beta]']
    assert (output / entries[first]['junit']).parent.joinpath('run/ran').read_text() == 'value'


def test_missing_pytest_node_fails_without_module_fallback(portable):
    source = "def test_visible(): raise AssertionError('unselected case ran')"
    result, output = portable({'test_nodes.py': source}, '--suite', 'test_nodes.py::test_absent')
    assert result.returncode == 1
    (entry,) = json.loads((output / 'summary.json').read_text())['suites']
    assert entry['suite'] == 'tests/test_nodes.py::test_absent' and entry['status'] == 'failed'
    assert entry['returncode'] != 0 and not entry.get('tests', 0)
    assert 'unselected case ran' not in (output / entry['log']).read_text()


def test_list_keeps_exact_node_ids_without_collecting(portable):
    result, _ = portable({'test_nodes.py': 'raise RuntimeError("no collection in --list")'},
                         '--list', '--suite', 'test_nodes.py::TestGroup::test_case')
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report['selected'] == ['tests/test_nodes.py::TestGroup::test_case']
    assert report['drivers'] == dict.fromkeys(report['selected'], 'pytest')
    assert not report['suites']


@pytest.mark.parametrize('names, reason', [
    (['test_nodes.py', 'test_nodes.py::test_case'], 'cannot combine a whole suite'),
    (['test_nodes.py::'], 'invalid pytest node selector'),
])
def test_node_selection_rejects_empty_or_overlapping_whole_suite(portable, names, reason):
    result, _ = portable({'test_nodes.py': 'def test_case(): pass'}, '--list',
                         *(value for name in names for value in ('--suite', name)))
    assert result.returncode == 2 and reason in result.stderr


@pytest.mark.parametrize('node', [False, True])
def test_case_shards_partition_all_collected_cases_and_keep_failures(portable, node):
    filename = 'test_sharded.py'
    source = """import pytest
@pytest.mark.parametrize('value', range(7))
def test_value(value):
    assert value != 4
"""
    if node:
        source += '\ndef test_unselected(): assert False\n'
    requested = filename + ('::test_value' if node else '')
    observed = set()
    for shard in range(1, 4):
        result, output = portable({filename: source}, '--suite', requested,
                                  '--case-shard', f'{shard}/3')
        data = json.loads((output / 'summary.json').read_text())
        entry, = data['suites']
        assert entry['case_shard'] == f'{shard}/3'
        import xml.etree.ElementTree as ET
        cases = {node.get('name') for node in ET.parse(output / entry['junit']).findall('.//testcase')}
        assert not observed.intersection(cases)
        observed.update(cases)
        assert result.returncode == (1 if 'test_value[4]' in cases else 0)
        shutil.rmtree(output)
    assert observed == {f'test_value[{value}]' for value in range(7)}


@pytest.mark.parametrize('shard', ['0/2', '3/2', '1/1', 'invalid', '2/2'])
def test_invalid_or_empty_case_shards_fail(portable, shard):
    result, _ = portable({'test_one.py': 'def test_one(): pass'}, '--suite', 'test_one.py',
                         '--case-shard', shard)
    assert result.returncode != 0


def test_missing_prepared_aot_fails_without_running_source_tests(portable, tmp_path):
    elf = tmp_path / 'fixture.elf'
    elf.write_bytes(b'fixture')
    result, output = portable({'test_source.py': 'def test_source(): assert False'},
                              '--suite', 'test_source.py', '--elf', str(elf),
                              '--prepared-aot', str(tmp_path / 'absent'))
    data = json.loads((output / 'summary.json').read_text())
    assert result.returncode == 1
    assert data['status'] == data['aot']['status'] == 'failed'
    assert data['suites'] == []

@pytest.fixture
def prepared_aot(tmp_path, monkeypatch):
    from types import SimpleNamespace
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / 'tools'))
    from aot_stage import write_raw_translation_receipt
    compiler = shutil.which(os.environ.get('CXX', 'clang++')) or shutil.which('c++')
    if compiler is None:
        pytest.skip('compiler dependency scan requires a C++ compiler')
    project = tmp_path / '''project O'Neil "quoted" with spaces # and $'''
    runtime = project / 'upstream/runtime'
    recomp, include = runtime / 'core/recomp', runtime / 'core/runtime/include'
    recomp.mkdir(parents=True)
    include.mkdir(parents=True)
    (project / 'tools').mkdir()
    (project / 'native').mkdir()
    source = recomp / 'main.cpp'
    for name in ('main', 'r5900', 'elf', 'analysis', 'codegen'):
        (recomp / (name + '.cpp')).write_text('#include "bridge.hpp"\nint '+name+'_value = VALUE;\n')
    (recomp / 'bridge.hpp').write_text('#include "used.hpp"\n#if __has_include("optional.hpp")\n#include "optional.hpp"\n#endif\n')
    header = include / 'used.hpp'
    header.write_text('#define VALUE 1\n')
    unrelated = {
        'adapter': project / 'native/adapter.hpp',
        'orchestrator': project / 'tools/build_windows.py',
        'unused_header': include / 'unused.hpp',
    }
    for path in unrelated.values():
        path.write_text('unrelated current source\n')
    monkeypatch.setattr(run_portable, 'ROOT', project)
    monkeypatch.setattr(run_portable, 'RUNTIME', runtime)
    _, bound = run_portable.aot_source_files(compiler)
    assert set(bound) == {*(recomp / (name + '.cpp') for name in
                           ('main', 'r5900', 'elf', 'analysis', 'codegen')),
                          recomp / 'bridge.hpp', header}
    directory = tmp_path / 'aot'
    generated = directory / 'generated-raw'
    generated.mkdir(parents=True)
    elf, translator = tmp_path / 'boot.elf', directory / 'eerecomp'
    elf.write_bytes(b'controlled ELF boundary')
    translator.write_bytes(b'controlled translator boundary')
    entries = generated / 'bootstrap-entries.txt'
    entries.write_text('100000\n')
    unit = generated / 'unit_0000.cpp'
    unit.write_text('verified raw source')
    declarations = generated / 'units.hpp'
    declarations.write_text('// controlled declarations\n')
    sha = run_portable.digest
    receipt = {'status': 'passed', 'sources': {str(p.relative_to(project)): sha(p) for p in bound},
               'elf_sha256': sha(elf), 'compiler_sha256': sha(Path(compiler)),
               'compile_options': run_portable.aot_compile_options(),
               'eerecomp_sha256': sha(translator), 'bootstrap_entries': {'entry': '0x100000'},
               'commands': [[], [str(translator), str(elf), '--entries', str(entries), '--out', str(generated)]],
               'generated_sha256': {p.name: sha(p) for p in (entries, unit, declarations)}}
    raw_record = write_raw_translation_receipt(generated, {
        'translator': receipt['eerecomp_sha256'], 'elf': receipt['elf_sha256'],
        'entries': sha(entries), 'flags': [], 'compiler': receipt['compiler_sha256'],
        'sources': receipt['sources'], 'compile_options': receipt['compile_options']})
    receipt['raw_source_proof'] = {'format': 'at1-raw-source-proof-v1',
                                  'inputs': raw_record['inputs'], 'files': raw_record['files']}
    (directory / 'receipt.json').write_text(json.dumps(receipt))
    seeds, flags, calls = {'entry': 0x100000}, [], []
    monkeypatch.setitem(sys.modules, 'build_windows', SimpleNamespace(
        bootstrap_entries=lambda _: seeds, retail_aot_args=lambda _: flags))
    import native_plan
    verify_raw = native_plan.verify_raw
    emitted = {p.name: p.read_bytes() for p in (unit, declarations)}
    def replay(files, provenance, actual_elf, actual_translator, actual_entries):
        calls.append(files)
        assert (actual_elf, actual_translator, actual_entries) == (elf, translator, entries)
        def produce(command):
            assert command[:-2] == [str(translator), str(elf), '--entries', str(entries)]
            assert command[-2] == '--out'
            output = Path(command[-1])
            output.mkdir()
            for name, body in emitted.items():
                (output / name).write_bytes(body)
        return verify_raw(files, provenance, actual_elf, actual_translator, actual_entries, run=produce)
    monkeypatch.setattr(native_plan, 'verify_raw', replay)
    return SimpleNamespace(directory=directory, compiler=compiler, elf=elf, receipt=receipt, source=source,
                           header=header, optional=recomp/'optional.hpp', unit=unit, unrelated=unrelated,
                           seeds=seeds, flags=flags, calls=calls)


@pytest.mark.parametrize('name', ['adapter', 'orchestrator', 'unused_header'])
def test_prepared_aot_reuses_raw_after_unrelated_edits_and_replays_producer(prepared_aot, name):
    case = prepared_aot
    before = {p: p.read_bytes() for p in case.directory.rglob('*') if p.is_file()}
    assert run_portable.validate_prepared_aot(case.directory, case.compiler, case.elf) == case.receipt
    case.unrelated[name].write_text('current edited source\n')
    current = run_portable.validate_prepared_aot(case.directory, case.compiler, case.elf)
    assert len(case.calls) == 2
    assert current['raw_source_proof'] == case.receipt['raw_source_proof']
    assert {p: p.read_bytes() for p in before} == before


@pytest.mark.parametrize('change,message', [
    ('source', 'source/compiler/ELF binding drift'), ('header', 'source/compiler/ELF binding drift'),
    ('optional', 'source/compiler/ELF binding drift'), ('options', 'source/compiler/ELF binding drift'),
    ('seed', 'bootstrap binding drift'), ('flags', 'command/path drift'),
    ('output', 'generated bytes/inventory drift'),
])
def test_prepared_aot_refuses_changed_compiler_inputs_or_translation(prepared_aot, monkeypatch, change, message):
    case = prepared_aot
    if change == 'source':
        case.source.write_text('#include "bridge.hpp"\nint changed;\n')
    elif change == 'header':
        case.header.write_text('#define VALUE 2\n')
    elif change == 'optional':
        case.optional.write_text('#define NEW_DEPENDENCY 1\n')
    elif change == 'options':
        options = run_portable.aot_compile_options()
        monkeypatch.setattr(run_portable, 'aot_compile_options', lambda: [*options, '-DCHANGED'])
    elif change == 'seed':
        case.seeds['entry'] += 4
    elif change == 'flags':
        case.flags.append('--changed-discovery')
    else:
        case.unit.write_text('tampered raw source')
    with pytest.raises(ValueError, match=message):
        run_portable.validate_prepared_aot(case.directory, case.compiler, case.elf)
    assert not case.calls


def test_prepared_aot_raw_replay_rejects_rehashed_invalid_output(prepared_aot):
    case = prepared_aot
    case.unit.write_text('unknown generated source shape')
    case.receipt['generated_sha256'][case.unit.name] = run_portable.digest(case.unit)
    (case.directory / 'receipt.json').write_text(json.dumps(case.receipt))
    # Reissue the inventory to isolate the independent producer replay.
    raw_path = case.unit.parent / 'at1-raw-ee-translation.json'
    raw = json.loads(raw_path.read_text())
    raw['files'][case.unit.name] = run_portable.digest(case.unit)
    raw_path.write_text(json.dumps(raw))
    with pytest.raises(ValueError, match='raw translation source authenticity drift'):
        run_portable.validate_prepared_aot(case.directory, case.compiler, case.elf)
    assert len(case.calls) == 1


def test_prepared_retail_reuse_authenticates_raw_source(tmp_path):
    supplied = os.environ.get('AT1_AOT_RECEIPT')
    if not supplied:
        pytest.skip('requires a current prepared retail translation')
    original = Path(supplied).parent
    compiler = shutil.which(os.environ.get('CXX', 'clang++'))
    assert compiler, 'prepared retail proof requires its compiler'
    elf = Path(os.environ['AT1_ELF'])
    directory = tmp_path / 'rehashed raw'
    directory.mkdir()
    generated = directory / 'generated-raw'
    shutil.copytree(original / 'generated-raw', generated)
    shutil.copy2(original / 'eerecomp', directory / 'eerecomp')
    receipt = json.loads((original / 'receipt.json').read_text())
    receipt['commands'][1] = [part.replace(str(original), str(directory)) for part in receipt['commands'][1]]
    receipt_path = directory / 'receipt.json'
    receipt_path.write_text(json.dumps(receipt))
    run_portable.validate_prepared_aot(directory, compiler, elf)
    unit = generated / 'unit_0000.cpp'
    body = unit.read_bytes()
    anchor = b'case 299u: goto L_00102298;'
    assert body.count(anchor) == 1
    unit.write_bytes(body.replace(anchor, b'case 299u: goto L_0010229C;', 1))
    receipt['generated_sha256'][unit.name] = run_portable.digest(unit)
    receipt_path.write_text(json.dumps(receipt))
    raw_path = generated / 'at1-raw-ee-translation.json'
    raw = json.loads(raw_path.read_text())
    raw['files'][unit.name] = run_portable.digest(unit)
    raw_path.write_text(json.dumps(raw))
    with pytest.raises(ValueError, match='raw translation source authenticity drift'):
        run_portable.validate_prepared_aot(directory, compiler, elf)
