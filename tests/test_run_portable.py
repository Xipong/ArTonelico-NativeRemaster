"""Exercise the portable CLI against small throwaway checkouts; no game inputs."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest

import run_portable


STANDALONE_SUITE = 'input/test_pointer_aspect_gate.py'


def test_component_workflow_references_portable_suites():
    workflow = run_portable.ROOT / '.github/workflows/rendering-components.yml'
    suites = sorted(set(re.findall(r'\btests/(?:[\w-]+/)*test_[\w-]+\.py\b',
                                   workflow.read_text(encoding='utf-8'))))
    assert suites
    assert list(run_portable.select_suites(run_portable.discover_suites(), suites)) == suites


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


def test_only_registered_standalone_uses_its_entrypoint(portable):
    driver = STANDALONE_SUITE
    ordinary = 'test_has_main_but_no_tests.py'
    result, output = portable({
        driver: '''import os

def main():
    assert __debug__
    assert 'AT1_SYSTEM_MENU_GENERATED' not in os.environ
    print('ran registered standalone')
''',
        ordinary: '''def main():
    print('DO NOT RUN THIS')

if __name__ == '__main__':
    main()
''',
        'test_asset_portable_names.py': 'raise AssertionError("not selected")',
        'test_port_launcher.py': 'raise AssertionError("excluded")',
    }, '--suite', ordinary, '--suite', 'tests/' + driver)
    assert result.returncode == 1, result.stderr
    data = json.loads((output / 'summary.json').read_text())
    assert data['status'] == 'failed'
    assert data['selected'] == ['tests/' + driver, 'tests/' + ordinary]
    assert data['drivers'] == {'tests/' + ordinary: 'pytest', 'tests/' + driver: 'standalone'}
    assert 'tests/test_port_launcher.py' in data['excluded_suites']
    standalone, zero = data['suites']
    assert (zero['status'], zero['returncode'], zero['failure_reason']) == ('failed', 5, 'no_tests_collected')
    assert zero['tests'] == 0
    assert 'DO NOT RUN THIS' not in (output / zero['log']).read_text()
    assert (standalone['status'], standalone['returncode']) == ('passed', 0)
    assert 'tests' not in standalone and 'junit' not in standalone
    assert 'ran registered standalone' in (output / standalone['log']).read_text()
    assert data['totals']['tests'] == 0
    assert data['standalone_totals'] == {'passed': 1, 'failed': 0}


def test_failed_pytest_and_standalone_preserve_bounded_reasons(portable):
    result, output = portable({
        STANDALONE_SUITE: r'''import sys

def main():
    sys.stderr.write('error: cannot read C:\\Users\\private-user\\private.dat\n')
    sys.stderr.write('x' * 80000 + '\n')
    sys.stderr.write("FileNotFoundError: '/home/private-user/directory with spaces/private.dat'\n")
    return 17
''',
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
    }, '--suite', 'tests/' + STANDALONE_SUITE, '--suite', 'test_sample.py')
    assert result.returncode == 1, result.stderr
    raw = (output / 'summary.json').read_text()
    data = json.loads(raw)
    standalone, module = data['suites']
    assert (standalone['status'], standalone['returncode'], standalone['failure_reason']) == ('failed', 17, 'standalone_exit')
    assert 'FileNotFoundError' in standalone['output_excerpt']
    assert 'cannot read' in standalone['output_excerpt']
    assert 'truncated' in standalone['output_excerpt']
    assert 'private-user' not in raw and 'private checkout' not in raw and 'private output' not in raw
    for entry in (standalone, module):
        assert not Path(entry['log']).is_absolute()
        log = output / entry['log']
        assert log.stat().st_size < 20000
        assert 'private-user' not in log.read_text()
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


def test_missing_standalone_entrypoint_and_failed_aot_are_not_skips(portable):
    filename = STANDALONE_SUITE
    result, output = portable({filename: '"""Missing registered callable."""\n'},
                              '--suite', 'tests/' + filename, '--aot', '--elf', '/private/not-supplied/boot.elf')
    assert result.returncode == 1, result.stderr
    raw = (output / 'summary.json').read_text()
    data = json.loads(raw)
    assert data['aot']['status'] == 'failed' and 'FileNotFoundError' in data['aot']['error']
    assert 'not-supplied' not in raw
    (entry,) = data['suites']
    assert (entry['status'], entry['returncode']) == ('failed', 1)
    assert "KeyError: 'main'" in entry['output_excerpt']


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
    path = tests / STANDALONE_SUITE
    path.parent.mkdir()
    path.write_text('import time\ndef main():\n    print("reached fixture", flush=True)\n    time.sleep(20)\n')
    monkeypatch.setattr(run_portable, 'ROOT', tmp_path)
    monkeypatch.setattr(run_portable, 'SUITE_TIMEOUT', 1)
    output = tmp_path / 'output'
    output.mkdir()
    entry = run_portable.run_suite(path, output, '/bin/true', {}, tmp_path / 'elf')
    assert entry['status'] == 'failed'
    assert entry['returncode'] is None and entry['failure_reason'] == 'timeout'
    assert entry['timeout_seconds'] == 1 and 'tests' not in entry
    assert 'reached fixture' in entry['output_excerpt']
    assert 'reached fixture' in (output / entry['log']).read_text()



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
        STANDALONE_SUITE: 'def main(): return 0',
        'rendering/geometry/test_pointer_aspect_gate.py': case,
    }, '--list', '--suite', 'test_nested.py',
       '--suite', 'tests/rendering/geometry/test_pointer_aspect_gate.py')
    assert result.returncode == 0, result.stderr
    selection = json.loads(result.stdout)
    expected = ['tests/rendering/geometry/test_nested.py',
                'tests/rendering/geometry/test_pointer_aspect_gate.py']
    assert selection['selected'] == expected
    assert selection['drivers'] == dict.fromkeys(expected, 'pytest')


@pytest.mark.parametrize('name, reason', [
    ('test_same.py', 'ambiguous suite'),
    ('test_port_launcher.py', 'ambiguous suite'),  # exclusion must not hide ambiguity
    ('tests/test_port_launcher.py', 'unknown or nonportable suite'),
    ('not_the_owner/test_same.py', 'unknown or nonportable suite'),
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
        assert f'tests/{name}' in result.stderr
        assert f'tests/rendering/geometry/{name}' in result.stderr


def test_case_shards_partition_all_collected_cases_and_keep_failures(portable):
    filename = 'test_sharded.py'
    source = """import pytest
@pytest.mark.parametrize('value', range(7))
def test_value(value):
    assert value != 4
"""
    observed = set()
    for shard in range(1, 4):
        result, output = portable({filename: source}, '--suite', filename,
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

def test_prepared_aot_checks_exact_inputs_and_generated_inventory(tmp_path, monkeypatch):
    from types import SimpleNamespace
    directory = tmp_path / 'aot'
    generated = directory / 'generated-raw'
    generated.mkdir(parents=True)
    elf = tmp_path / 'boot.elf'
    compiler = tmp_path / 'clang++'
    source = tmp_path / 'translator.cpp'
    translator = directory / 'eerecomp'
    for path in (elf, compiler, source, translator):
        path.write_bytes(path.name.encode())
    entries = generated / 'bootstrap-entries.txt'
    entries.write_text('100000\n')
    unit = generated / 'unit_0000.cpp'
    unit.write_text('verified raw source')
    sha = run_portable.digest
    receipt = {'status': 'passed', 'sources': {source.name: sha(source)},
               'elf_sha256': sha(elf), 'compiler_sha256': sha(compiler),
               'eerecomp_sha256': sha(translator), 'bootstrap_entries': {'entry': '0x100000'},
               'commands': [[], [str(translator), str(elf), '--entries', str(entries),
                                  '--out', str(generated)]],
               'generated_sha256': {p.name: sha(p) for p in (entries, unit)},
               'resource_source_binding': {'verified': True}}
    (directory / 'receipt.json').write_text(json.dumps(receipt))
    monkeypatch.setattr(run_portable, 'ROOT', tmp_path)
    monkeypatch.setattr(run_portable, 'aot_source_files', lambda: ([source], [source]))
    monkeypatch.setitem(sys.modules, 'build_windows', SimpleNamespace(
        bootstrap_entries=lambda _: {'entry': 0x100000}, retail_aot_args=lambda _: []))
    monkeypatch.setitem(sys.modules, 'instrument_resource_units',
                        SimpleNamespace(validate=lambda *_: {'verified': True}))
    assert run_portable.validate_prepared_aot(directory, str(compiler), elf) == receipt
    unit.write_text('tampered raw source')
    with pytest.raises(ValueError, match='generated bytes/inventory drift'):
        run_portable.validate_prepared_aot(directory, str(compiler), elf)
    unit.write_text('verified raw source')
    source.write_text('changed translator')
    with pytest.raises(ValueError, match='source/compiler/ELF binding drift'):
        run_portable.validate_prepared_aot(directory, str(compiler), elf)
