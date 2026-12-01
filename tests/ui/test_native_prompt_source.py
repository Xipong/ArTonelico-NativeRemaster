"""Source-bound prompt rectangles preserve coverage, alpha/depth and continuation."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


@pytest.mark.parametrize('retail', [False, True], ids=['pinned-witnesses', 'retail-elf'])
def test_native_prompt_source_producer(retail):
    source = os.environ.get('AT1_PROMPT_ELF') or os.environ.get('AT1_ELF')
    if retail and not source:
        pytest.skip('requires the original retail ELF (AT1_PROMPT_ELF or AT1_ELF)')
    fixture = '--pinned-witnesses'
    if retail:
        elf = Path(source)
        assert hashlib.sha256(elf.read_bytes()).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
        fixture = str(elf)
    binary = Path(os.environ['AGENT_OBJ_DIR']) / ('native-prompt-source-retail' if retail else 'native-prompt-source-witnesses')
    output = Path(os.environ['AGENT_OUT_DIR'])
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
               '-Wl,--gc-sections', '-pthread', '-I' + str(ROOT / 'native'),
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               str(ROOT / 'tests/ui/native_prompt_source_cpu.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    prefix = 'native-prompt-source-retail' if retail else 'native-prompt-source-witnesses'
    run = subprocess.run([str(binary), fixture, str(output / (prefix + '.bin'))],
                         text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    # Seventeen retail sources: fifteen contain confirm and cancel, two only cancel.
    # Each mapped token is exercised on keyboard/mouse, PlayStation and Xbox.
    assert result['checks'] >= 343 and result['source_device_cases'] == (15 * 2 + 2) * 3
    assert result['source_draw_cases'] == result['source_device_cases'] * 4
    (output / (prefix + '.json')).write_text(json.dumps(result) + '\n')

