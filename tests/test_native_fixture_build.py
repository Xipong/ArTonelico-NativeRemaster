"""Exercise native fixture construction and failure reporting with real programs."""
import subprocess

import pytest

from native_fixture_build import NativeProgram, WARNINGS


def test_translation_units_keep_their_own_names_and_changed_dependencies(tmp_path):
    a, b = tmp_path / 'a', tmp_path / 'b'
    a.mkdir()
    b.mkdir()
    header = a / 'value.hpp'
    header.write_text('#define VALUE 13\n')
    (a / 'same.cpp').write_text('#include "value.hpp"\nint value() { return VALUE; }\n')
    (b / 'same.cpp').write_text('#include <cstdio>\nint value();\n'
                              'int main() { std::printf("%d\\n", value()); }\n')
    program = NativeProgram((a / 'same.cpp', b / 'same.cpp'), flags=WARNINGS)
    first = program.build(tmp_path / 'first/program')
    assert subprocess.check_output([first], text=True) == '13\n'
    header.write_text('#define VALUE 29\n')
    second = program.build(tmp_path / 'second/program')
    assert subprocess.check_output([second], text=True) == '29\n'
    assert subprocess.check_output([first], text=True) == '13\n'


def test_run_contract_reports_exit_status_and_missing_witness(tmp_path):
    source = tmp_path / 'status.cpp'
    source.write_text('#include <cstdio>\nint main(int argc, char **) {\n'
                      'std::puts("actual witness"); return argc > 1 ? 7 : 0; }\n')
    program = NativeProgram((source,), flags=WARNINGS)
    program.test(expect=('actual witness',))(tmp_path / 'pass')
    with pytest.raises(AssertionError, match='actual witness'):
        program.test(args=('fail',))(tmp_path / 'failure')
    with pytest.raises(AssertionError, match='actual witness'):
        program.test(expect=('missing witness',))(tmp_path / 'missing')


def test_compiler_failure_does_not_publish_an_executable(tmp_path):
    source = tmp_path / 'invalid.cpp'
    source.write_text('#error intentional source rejection\n')
    binary = tmp_path / 'refused'
    with pytest.raises(subprocess.CalledProcessError):
        NativeProgram((source,)).build(binary)
    assert not binary.exists()
