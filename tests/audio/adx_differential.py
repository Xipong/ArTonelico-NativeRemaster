"""Run native ADX leaves against the original instructions from the retail ELF."""
from dataclasses import dataclass
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_audio_units as hooks


@dataclass(frozen=True)
class Channel:
    unit: str
    pair: str
    pair_end: str
    block: str
    block_end: str
    epilogue: str
    decoder: str


MONO = Channel('unit_00AF.cpp', '003BFEB8', '003BFF68', '003BFE58', '003BFF98',
               '    set32(c.r[10], c.r[10].w[0] + 1u);', 'decode_adx_pair')
STEREO = Channel('unit_00B0.cpp', '003C04E8', '003C0658', '003C0418', '003C06AC',
                 '    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));', 'decode_adx_stereo_pair')


def instrumented(work):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        pytest.skip('requires retail ELF and generated EE units')
    raw = Path(raw)
    binding = hooks.snapshot(raw, elf)
    output = work / 'instrumented'
    hooks.instrument(raw, output, elf, binding)
    return raw, elf, output, binding


def run_cpu(work, fixture, elf):
    binary = work / fixture
    cmd = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wall', '-Wextra',
           '-Werror', '-Wno-unused-label', '-I' + str(work), '-I' + str(ROOT / 'native'),
           '-I' + str(ROOT / 'upstream/runtime/runtime/include'), Path(__file__).with_name(fixture + '_cpu.cpp'),
           ROOT / 'native/at1_adx_decoder.cpp', '-o', binary]
    if os.environ.get('AT1_ADX_SANITIZE') == '1':
        cmd += ['-fsanitize=undefined', '-fno-sanitize-recover=all']
    subprocess.run(cmd, check=True, timeout=90)
    result = subprocess.run([binary, elf], check=True, stdout=subprocess.PIPE, text=True, timeout=180)
    return json.loads(result.stdout)


def receipt(fixture, result):
    if out := os.environ.get('AGENT_OUT_DIR'):
        (Path(out) / (fixture.replace('_', '-') + '.json')).write_text(json.dumps(result) + '\n')


def leaf(work, fixture, channel, *, block=False):
    raw, elf, output, binding = instrumented(work)
    original = (raw / channel.unit).read_text()
    native = (output / channel.unit).read_text()
    start = 'L_' + (channel.block if block else channel.pair) + ':\n'

    def body(source):
        begin = source.index(start)
        return source[begin:source.index(channel.epilogue, begin)]

    if block:
        end = 'L_' + channel.block_end + ': return;'
        bodies = [('original_block', body(original) + end), ('native_block', body(native) + end)]
    else:
        loop = body(original)
        end = 'L_' + channel.pair_end + ':'
        bodies = [('original_pair', loop[:loop.index(end)] + end + ' return;\n'),
                  ('original_loop', loop), ('native_loop', body(native))]
    with (work / (fixture + '_aot.inc')).open('w') as stream:
        for name, instructions in bodies:
            instructions = instructions.replace('ps2::at1_native_music::' + channel.decoder + '(c)', 'ps2::pair(c)')
            stream.write('namespace ' + name + ' {using namespace ps2;void run(Cpu &c){' + instructions + '}}\n')
    result = run_cpu(work, fixture, elf)

    broken = work / 'broken'
    broken.mkdir()
    for name in binding['files']:
        if name == channel.unit:
            (broken / name).write_text(original.replace(start, start + '    c.budget -= 1;\n'))
        else:
            (broken / name).symlink_to((raw / name).resolve())
    with pytest.raises(ValueError):
        hooks.instrument(broken, work / 'refused', elf, hooks.snapshot(broken, elf))
    return result
