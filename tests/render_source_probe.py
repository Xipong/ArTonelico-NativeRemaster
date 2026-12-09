"""Compile authenticated render-source CPU witnesses and check their case output."""
from importlib import import_module
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]


def load_stage(name):
    tools = str(ROOT / 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    return import_module(name)


def instrument_resident_unit(stage, name, source, image):
    residency = load_stage('instrument_texture_residency_units')
    return residency.instrument_unit(name, stage.instrument_unit(name, source, image), image)


def retail_inputs():
    raw, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires retail AT1_ELF and raw AT1_GENERATED')
    return Path(raw), Path(elf)


def compile_probe(source, folder, *, compiler='g++', includes=(), timeout=120):
    binary = folder / source.stem
    headers = [folder, ROOT / 'native', ROOT / 'upstream/runtime/runtime/include', *includes]
    command = [*shlex.split(os.environ.get('CXX', compiler)), '-std=c++20', '-O1',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
               *('-I' + str(path) for path in headers), str(source), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command.extend(['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie'])
    subprocess.run(command, check=True, timeout=timeout)
    return binary


def run_case(probe, case, timeout=30):
    binary, elf = probe
    result = subprocess.run([binary, elf, case], capture_output=True, text=True, timeout=timeout)
    assert result.returncode == 0 and f'PASS {case}' in result.stdout, result.stdout + result.stderr


def oracle_function(name, body):
    """Use the retail PCs as entry points and route direct AOT calls to the witness."""
    body = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'callee(c,0x\1,\2,depth+1)', body)
    labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
    cases = ''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)
    return (f'void {name}(Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{\n'
            f'switch(pc){{{cases}default:throw std::runtime_error("unexpected {name} entry");}}\n'
            f'{body}\n}}\n')
