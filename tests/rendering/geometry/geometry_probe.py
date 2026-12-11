"""Shared native builds and retail call boundaries for geometry probes."""
import re
from pathlib import Path

from native_fixture_build import NativeProgram, SANITIZERS, SECTIONS, WARNINGS, run_native

HERE = Path(__file__).resolve().parent
RUNTIME = 'upstream/runtime/runtime/include'
INCLUDES = ('native', RUNTIME, 'upstream/runtime/engine/include')
WIDESCREEN = 'native/at1_widescreen.cpp'
ASAN = {'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'}


def visibility_probe(folder, subject, compiler):
    return NativeProgram(
        (WIDESCREEN, HERE / f'native_{subject}_visibility_cpu.cpp'), (*INCLUDES, folder),
        ('-mavx2', '-O1', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-deprecated-declarations',
         '-Wno-misleading-indentation', *SANITIZERS),
        compiler=compiler, compiler_env='AT1_VISIBILITY_CXX', timeout=None,
    ).build(folder / f'{subject}-visibility', jobs=1)


def check_sdk(folder, name, marker, *args, timeout=30):
    program = NativeProgram(
        (HERE / f'{name}_cpu.cpp',), (folder, 'native', RUNTIME),
        ('-O1', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-unused-parameter', '-Wno-attributes', *SANITIZERS),
        compiler='g++',
    )
    run_native(program.build(folder / name), *args, expect=(marker,), environment=ASAN, timeout=timeout)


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
