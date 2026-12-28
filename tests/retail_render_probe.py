"""Compile a renderer fixture with extracted retail AOT and check its named cases."""
from importlib import import_module
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

from aot_slices import pc_function, retarget_aot_calls

ROOT = Path(__file__).resolve().parents[1]


def load_stage(name):
    tools = str(ROOT / 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    return import_module(name)


def retail_inputs():
    raw = os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    return Path(raw), Path(elf)


def build_probe(binary, elf, source, *, timeout=120, compiler='g++', includes=()):
    flags = ['-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes']
    for directory in (binary.parent, ROOT / 'native', ROOT / 'upstream/runtime/runtime/include', ROOT / 'upstream/runtime/core/runtime/include', *includes):
        flags.extend(['-I', directory])
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        flags.extend(['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie'])
    subprocess.run([*shlex.split(os.environ.get('CXX', compiler)), *flags, source, '-o', binary],
                   check=True, timeout=timeout)
    return binary, elf


def check_case(probe, case, *, timeout=30):
    result = subprocess.run([*probe, case], capture_output=True, text=True, timeout=timeout)
    assert result.returncode == 0 and f'PASS {case}' in result.stdout, result.stdout + result.stderr


def dispatch_body(name, body, label):
    return pc_function(name, retarget_aot_calls(body), f'throw std::runtime_error("unexpected {label} entry");')

def texture_pc_function(name, body, on_unknown):
    body = re.sub(r'if \(t - 0x0033C000u.*?return dispatch\(c, 0u, depth\);',
                  'pc=t;goto dispatch_pc;', body)
    return pc_function(name, retarget_aot_calls(body), on_unknown, redispatch=True)
