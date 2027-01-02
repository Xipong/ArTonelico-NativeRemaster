"""Run native ADX leaves against the original instructions from the retail ELF."""
from dataclasses import dataclass
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from aot_stage import sha
from aot_slices import block as aot_block
from native_fixture_build import NativeProgram, WARNINGS, runtime_core
from native_compilation_fixture import compilation, assert_raw_mutations_rejected


@dataclass(frozen=True)
class Channel:
    unit: str
    pair: str
    pair_end: str
    block: str
    block_end: str
    epilogue: str
    decoder: str
    pair_elf_sha: str
    block_elf_sha: str


MONO = Channel('unit_00AF.cpp', '003BFEB8', '003BFF68', '003BFE58', '003BFF98',
               '    set32(c.r[10], c.r[10].w[0] + 1u);', 'decode_adx_pair',
               '09913dd07d2c09eba9d3925d1f73eae988c571874c920ae6fe6570e05d703e0f',
               'f6660438e26bb456f89d34c45679e5ff4ca0e0db7146b5cc60d69adae5c4b547')
STEREO = Channel('unit_00B0.cpp', '003C04E8', '003C0658', '003C0418', '003C06AC',
                 '    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));', 'decode_adx_stereo_pair',
                 '493dcbc8bf4c3ec8d17126edaa803594e244778943c0e4c15e14a8a8db844c9d',
                 'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')

STEREO_ROUTINE = (0x3C0390, 0x3C0748, '37f636016e024192706e50efadef6e909a1d25358d3bf78e06aa3768c369139d')


def instrumented():
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        pytest.skip('requires retail ELF and generated EE units')
    raw = Path(raw)
    return raw, elf, compilation('audio', raw=raw, elf=elf)


def decoder_binary(work, fixture, *, sanitize=True, warnings=True, lossless=False):
    runtime = ROOT / 'upstream/runtime/runtime'
    iop = runtime / 'src/iop'
    sources = [Path(__file__).with_name(fixture + '_cpu.cpp'), 'native/at1_adx_decoder.cpp']
    includes = [work, 'native']
    flags = ['-O2']
    if warnings:
        flags.extend((*WARNINGS, '-Wno-unused-label'))
    if sanitize:
        flags.extend(('-fsanitize=undefined', '-fno-sanitize-recover=all'))
    if lossless:
        includes.append(iop)
        sources.append(runtime_core() / 'runtime/src/iop/native_lossless_music.cpp')
    return NativeProgram(tuple(sources), includes=(*includes, runtime / 'include'), flags=tuple(flags),
                         compiler='g++', timeout=90).build(work / fixture)


def run_cpu(work, fixture, elf):
    binary = decoder_binary(work, fixture, sanitize=os.environ.get('AT1_ADX_SANITIZE') == '1')
    result = subprocess.run([binary, elf], check=True, stdout=subprocess.PIPE, text=True, timeout=180)
    return json.loads(result.stdout)


def count_calls(body):
    for channel, counter in ((MONO, 'mono_pair'), (STEREO, 'stereo_pair')):
        body = body.replace(f'ps2::at1_native_music::{channel.decoder}(c)', f'ps2::{counter}(c)')
    return body


def write_job_oracle(path, product, *, scheduler=False):
    """Keep the caller fixed for the decode-job test; include slot dispatch for the scheduler."""
    job_end, job_hash = ((0x3AC2E8, '48a2d5dbda97c7a7417598dcfddafa86b80e80f91561537c3c784eb20ee50d1a')
                         if scheduler else
                         (0x3AC278, '49f60522ec17250fd0d3656703920cbdcca39c92f05c3793a2fabbae82861044'))
    entries = 'if(entry==12)goto L_003AC170; if(entry==13)goto L_003AC180;'
    if scheduler:
        entries += 'if(entry==18)goto L_003AC278;'
    sections = (
        ('unit_00AF', 0x3BFDE8, 0x3BFFC8, '7b7cf542b649909358bb66d5b571b5e2d1c0b2f577ecd25cfbf5f74e99aef724',
         'if(entry!=322)throw std::runtime_error("downmix not qualified");'),
        ('unit_00B0', *STEREO_ROUTINE,
         'if(entry!=33)throw std::runtime_error("bad stereo entry"); goto L_003C06D8;'),
        ('unit_00AB', 0x3AC170, job_end, job_hash, entries + 'throw std::runtime_error("bad job entry");'),
    )
    with path.open('w') as stream:
        for name, units in [('original', product.original), ('native', product.files)]:
            print(f'namespace {name} {{using namespace ps2; constexpr unsigned kMaxDepth=8;', file=stream)
            for unit, *_ in sections:
                print(f'void {unit}(Cpu&,unsigned,unsigned);', file=stream)
            for unit, begin, end, digest, entry in sections:
                source = product.original if unit == 'unit_00AB' and not scheduler else units
                body = aot_block(source[unit + '.cpp'].decode(), begin, end)
                if name == 'original':
                    assert sha(body.encode()) == digest, unit
                body = body.replace('[[clang::musttail]]', '')
                print(f'void {unit}(Cpu &c,unsigned entry,[[maybe_unused]] unsigned depth){{',
                      entry.replace(';', ';\n'), count_calls(body), '}', sep='\n', file=stream)
            print('}', file=stream)


def receipt(fixture, result):
    if out := os.environ.get('AGENT_OUT_DIR'):
        (Path(out) / (fixture.replace('_', '-') + '.json')).write_text(json.dumps(result) + '\n')


def leaf(work, fixture, channel, *, block=False):
    raw, elf, product = instrumented()
    original = product.original[channel.unit].decode()
    native = product.files[channel.unit].decode()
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
            stream.write('namespace ' + name + ' {using namespace ps2;void run(Cpu &c){' + count_calls(instructions) + '}}\n')
    result = run_cpu(work, fixture, elf)
    stop = 'L_' + (channel.block_end if block else channel.pair_end) + ':\n'
    result['aot_sha256'] = sha(original[original.index(start):original.index(stop)].encode())
    result['elf_leaf_sha256'] = channel.block_elf_sha if block else channel.pair_elf_sha

    assert_raw_mutations_rejected(work, [(channel.unit,
        original.replace(start, start + '    c.budget -= 1;\n').encode())], raw=raw, elf=elf)
    return result
