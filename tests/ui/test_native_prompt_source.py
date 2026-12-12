"""Source-bound prompt rectangles preserve coverage, alpha/depth and continuation."""

import hashlib
import json
import os
from pathlib import Path

import pytest
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native


@pytest.fixture(scope='module')
def prompt_source():
    program = NativeProgram(
        ('tests/ui/native_prompt_source_cpu.cpp',),
        includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
        flags=('-O1', '-g', *WARNINGS, *SECTIONS, '-pthread'), link=('-Wl,--gc-sections',),
        compiler='g++', sanitize_env='AT1_UI_SANITIZE', timeout=90,
    )
    return program.build(Path(os.environ['AGENT_OBJ_DIR']) / 'native-prompt-source')


@pytest.mark.parametrize('retail', [False, True], ids=['pinned-witnesses', 'retail-elf'])
def test_native_prompt_source_producer(retail, prompt_source):
    source = os.environ.get('AT1_PROMPT_ELF') or os.environ.get('AT1_ELF')
    if retail and not source:
        pytest.skip('requires the original retail ELF (AT1_PROMPT_ELF or AT1_ELF)')
    fixture = '--pinned-witnesses'
    if retail:
        elf = Path(source)
        assert hashlib.sha256(elf.read_bytes()).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
        fixture = str(elf)
    output = Path(os.environ['AGENT_OUT_DIR'])
    prefix = 'native-prompt-source-retail' if retail else 'native-prompt-source-witnesses'
    run = run_native(prompt_source, fixture, output / (prefix + '.bin'))
    result = json.loads(run.stdout)
    # Seventeen retail sources: fifteen contain confirm and cancel, two only cancel.
    # Each mapped token is exercised on keyboard/mouse, PlayStation and Xbox.
    assert result['checks'] >= 343 and result['source_device_cases'] == (15 * 2 + 2) * 3
    assert result['source_draw_cases'] == result['source_device_cases'] * 4
    (output / (prefix + '.json')).write_text(json.dumps(result) + '\n')

