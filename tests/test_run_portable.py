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
            (tests / name).write_text(source)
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
    driver = 'test_pointer_aspect_gate.py'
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
    }, '--suite', ordinary, '--suite', driver)
    assert result.returncode == 1, result.stderr
    data = json.loads((output / 'summary.json').read_text())
    assert data['status'] == 'failed'
    assert data['selected'] == [ordinary, driver]
    assert data['drivers'] == {ordinary: 'pytest', driver: 'standalone'}
    assert 'test_port_launcher.py' in data['excluded_suites']
    zero, standalone = data['suites']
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
        'test_pointer_aspect_gate.py': r'''import sys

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
    }, '--suite', 'test_pointer_aspect_gate.py', '--suite', 'test_sample.py')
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
    assert module['junit'] == 'test_sample/results.xml'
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
    filename = 'test_pointer_aspect_gate.py'
    result, output = portable({filename: '"""Missing registered callable."""\n'},
                              '--suite', filename, '--aot', '--elf', '/private/not-supplied/boot.elf')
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
    path = tests / 'test_pointer_aspect_gate.py'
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
