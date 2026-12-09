"""Compile a renderer fixture with extracted retail AOT and check its named cases."""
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


def retail_inputs():
    raw = os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    return Path(raw), Path(elf)


def build_probe(binary, elf, source, *, timeout=120, compiler='g++', includes=()):
    flags = ['-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes']
    for directory in (binary.parent, ROOT / 'native', ROOT / 'upstream/runtime/runtime/include', *includes):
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
    body = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'callee(c,0x\1,\2,depth+1)', body)
    labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
    dispatch = ''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)
    return [f'void {name}(Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',
            f'switch(pc){{{dispatch}default:throw std::runtime_error("unexpected {label} entry");}}', body, '}']
