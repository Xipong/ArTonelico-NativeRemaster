"""Shared native builds and retail call boundaries for geometry probes."""
import hashlib
import os
import re
from pathlib import Path

import pytest
from native_fixture_build import ROOT, NativeProgram, SANITIZERS, SECTIONS, WARNINGS, run_native

HERE = Path(__file__).resolve().parent
RUNTIME = 'upstream/runtime/runtime/include'
INCLUDES = ('native', RUNTIME, 'upstream/runtime/engine/include')
WIDESCREEN = 'native/at1_widescreen.cpp'
ASAN = {'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'}


def original_inputs():
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        pytest.skip('exact original AT1_ELF and raw AT1_GENERATED required')
    return Path(raw), elf


def visibility_inputs():
    from aot_stage import ELF_SIZE, ELF_SHA256
    generated, elf = original_inputs()
    data = elf.read_bytes()
    assert len(data) == ELF_SIZE and hashlib.sha256(data).hexdigest() == ELF_SHA256
    return generated, elf, data


def retarget_boundary(body, callee):
    """Call the controlled guest boundary at the original stack-limit continuation."""
    return re.sub(
        r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
        rf'{callee}(c, \1);', body)


def visibility_probe(folder, subject, compiler, *, timing=None, extra_sources=(), jobs=1):
    return NativeProgram(
        (WIDESCREEN, HERE / f'native_{subject}_visibility_cpu.cpp', *extra_sources),
        (*INCLUDES, folder, *((HERE,) if extra_sources else ())),
        ('-mavx2', '-O1', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-deprecated-declarations',
         '-Wno-misleading-indentation', *SANITIZERS),
        compiler=compiler, compiler_env='AT1_VISIBILITY_CXX', timeout=None,
    ).build(folder / f'{subject}-visibility', jobs=jobs, **({'timing': timing} if timing else {}))


def retail_cases(name, cases, oracle, *, timeout=120, case_timeout=30, include=None, source=None):
    """Compile one authenticated oracle per module and isolate each named case in a process."""
    from retail_render_probe import build_probe, check_case, retail_inputs

    @pytest.fixture(scope='module')
    def probe(tmp_path_factory):
        raw, elf = retail_inputs()
        stem = name.replace('_', '-')
        folder = tmp_path_factory.mktemp(stem)
        lines = oracle(raw, elf, folder)
        (folder / f'{include or name}_oracle.inc').write_text('\n'.join(lines) + '\n')
        return build_probe(folder / stem, elf, HERE / (source or f'native_{name}_cpu.cpp'), timeout=timeout)

    @pytest.mark.parametrize('case', cases)
    def check(probe, case):
        check_case(probe, case, timeout=case_timeout)

    return probe, check


def record_cases(name, label, ranges, cases, *, owner=None, callback=False):
    from native_compilation_fixture import planned_sources
    from aot_stage import source_block
    from retail_render_probe import dispatch_body

    def oracle(raw, elf, folder):
        planned = planned_sources(raw, elf, ('texture_readiness' if owner else 'screen',))
        image = elf.read_bytes() if owner else None
        block = owner.block if owner else source_block
        for kind in ('raw', 'native'):
            for unit, spans in ranges.items():
                if kind == 'raw':
                    source = (raw / unit).read_text()
                elif owner:
                    source = owner.instrument_unit(unit, planned[unit], image)
                else:
                    source = planned[unit]
                # The projected-record native continuation has no raw entry.
                body = ''.join(block(source, start, end) for start, end, *_ in spans
                               if not (owner and kind == 'raw' and start == 0x136aa0))
                function = kind + unit[5:9]
                if callback:
                    function = 'native_aot' if kind == 'native' else 'raw'
                yield from dispatch_body(function, body, label)

    return retail_cases(name, cases, oracle)


def build_with_owners(binary, owners, sources, includes, *, flags=(), owner_flags=(), probe_flags=()):
    """Keep full generated units in a shared library. Unrelated guest routines stay unresolved."""
    library = NativeProgram(
        owners, includes, (*flags, '-O0', '-fPIC', *owner_flags), link=('-shared',), compiler='clang++',
    ).build(binary.with_suffix('.so'), jobs=1)
    return NativeProgram(
        sources, includes, (*flags, '-O1', *probe_flags), link=(library, '-Wl,--allow-shlib-undefined'),
        compiler='clang++',
    ).build(binary, jobs=1)


def sdk_oracle(output, parts, callees, label, *, pass_depth=False):
    """Drive every retired PC through the dispatch table of the same extracted function."""
    from aot_slices import pc_dispatch, pc_labels
    depth = ',unsigned depth=0' if pass_depth else ''
    local = '' if pass_depth else '[[maybe_unused]]constexpr unsigned depth=0;'
    lines = ['namespace proof {', *callees, '}', 'namespace extracted {using namespace ps2;using namespace proof;']
    retired = []
    for name, body in parts.items():
        dispatch = pc_dispatch(body, f'throw std::runtime_error("unexpected {label} source entry");')
        lines.extend((f'void {name}(Cpu &c,unsigned pc{depth}){{{local}', dispatch, body, '}'))
        if name.startswith('retired_'):
            labels = pc_labels(body)
            assert labels, f'no retired entry points in {name}'
            retired.extend(f'{{{name},0x{pc}u}},' for pc in labels)
    signature = 'Cpu&,unsigned,unsigned' if pass_depth else 'Cpu&,unsigned'
    lines.extend((f'struct Retired {{void (*run)({signature});unsigned pc;}};',
                  'constexpr Retired retired[]{', *retired, '};', '}'))
    output.write_text('\n'.join(lines) + '\n')


def check_sdk(folder, name, marker, *args, timeout=30):
    program = NativeProgram(
        (HERE / f'{name}_cpu.cpp',), (folder, 'native', RUNTIME),
        ('-O1', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-unused-parameter', '-Wno-attributes', *SANITIZERS),
        compiler='g++',
    )
    run_native(program.build(folder / name), *args, expect=(marker,), environment=ASAN, timeout=timeout)


def writer_inputs():
    raw = os.environ.get('AT1_GENERATED') or os.environ.get('AT1_WIDE_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires retail ELF and original generated AOT')
    return Path(raw), Path(elf)


def writer_parts(write, original, native, spans):
    from aot_stage import source_block_with_newline
    for unit, first, last, label in spans:
        key = f'unit_{unit}.cpp'
        for role, files in (('oracle', original), ('native', native)):
            body = source_block_with_newline(files[key], first, last)
            yield write(f'{role}_{label}', body, first, last)


def check_screen_writer(folder, source, elf, marker, *, widescreen=False, sanitize=False):
    sources = (WIDESCREEN, source) if widescreen else (source,)
    flags = ('-O1', '-w', *SECTIONS, '-Wl,--gc-sections')
    program = NativeProgram(sources, (*INCLUDES, folder), flags + (SANITIZERS if sanitize else ()),
                            compiler='g++', timeout=180)
    run_native(program.build(folder / source.stem, jobs=1), elf, expect=(marker,),
               environment=ASAN if sanitize else (), timeout=90)


def writer_function(sources):
    """Both the oracle and the migrated writer call the same controlled CPU boundary."""
    targets = {(name[5:9], int(slot)): int(pc, 16) for name, source in sources.items()
               for slot, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', source)}

    def callee(match):
        pc = targets[match[1], int(match[2])]
        return f'test_callee(c,0x{pc:x}u)'

    def function(label, block, entry, end):
        block = re.sub(r'unit_([0-9A-F]{4})\(c, (\d+)u, depth \+ 1u\)', callee, block)
        return (f'void {label}(ps2::Cpu &c) {{ using namespace ps2; unsigned depth=0;\n'
                f'    goto L_{entry:08X};\n{block}\nL_{end:08X}: return;\n}}\n')
    return function
