#!/usr/bin/env python3
"""Regression for public issue 50: the build survives a generated unit that makes the compiler crash.

scripts/build_units.sh runs ninja; when a unit crashes the compiler it builds that one unit again, a step lower (same flags once,
-O1, -O0, -O0 -mno-avx2), and cmake/lowopt.cmake gives the flags to that file only. No game data is used: the "units" are tiny
files that crash the real clang on purpose with `#pragma clang __debug crash` when a macro says so (__OPTIMIZE__ is set from -O1
up, __AVX2__ with -mavx2), plus a launcher that fakes one crash that goes away at the second try.

    python tests/build_fallback.py                       # the clang++ in PATH (scripts/cxx.sh style)
    PS2_TEST_CXX=/path/to/clang++ python tests/build_fallback.py   # another compiler, e.g. a wrapper that runs the Windows clang++.exe under Wine

Needs bash, cmake, ninja and clang++. Exit 0 when everything passes.
"""
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
cxx = os.environ.get('PS2_TEST_CXX') or shutil.which('clang++')
bash = shutil.which('bash')
for tool, found in (('clang++', cxx), ('cmake', shutil.which('cmake')), ('ninja', shutil.which('ninja')), ('bash', bash)):
    if not found:
        raise SystemExit('%s is needed for this test' % tool)

x86 = platform.machine().lower() in ('x86_64', 'amd64')
checks = []


def check(name, ok, detail=''):
    checks.append(ok)
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', name, (' (%s)' % detail) if detail and not ok else ''))


def posix(p):
    """Paths for bash and cmake: forward slashes (Git Bash on Windows takes C:/... too)."""
    return str(p).replace('\\', '/')


with tempfile.TemporaryDirectory(prefix='ps2-build-fallback-') as temp:
    work = Path(temp)
    gen = work / 'generated'
    gen.mkdir()
    ok_unit = 'namespace gen { int %s() { return %d; } }\n'
    crash_if = '#if %s\n#pragma clang __debug crash\n#endif\n'
    units = {
        'unit_0001.cpp': ok_unit % ('u1', 1),                                   # fine
        'unit_0002.cpp': crash_if % 'defined(__OPTIMIZE__)' + ok_unit % ('u2', 2),   # crashes at -O3 and -O1, fine at -O0
        'unit_0003.cpp': crash_if % 'defined(__AVX2__)' + ok_unit % ('u3', 3),       # crashes while -mavx2 is on
        'unit_0004.cpp': ok_unit % ('u4', 4),                                   # fine, the launcher fakes one crash
        'unit_0005.cpp': ok_unit % ('u5', 5),                                   # fine
    }
    for name, text in units.items():
        (gen / name).write_text(text)
    (work / 'main.cpp').write_text('namespace gen { int u1(); int u2(); int u3(); int u4(); int u5(); }\n'
                                   'int main() { return gen::u1() + gen::u2() + gen::u3() + gen::u4() + gen::u5() == 15 ? 0 : 1; }\n')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(fallback_test CXX)
file(GLOB UNITS CONFIGURE_DEPENDS "${GEN}/*.cpp")
add_library(ps2game STATIC ${UNITS})
include("${LOWOPT}")
ps2_lowopt_apply(ps2game)
add_executable(ps2run main.cpp)
target_link_libraries(ps2run PRIVATE ps2game)
''')
    # a launcher in front of the compiler: the first compile of unit_0004.cpp "crashes" like clang does, the second one works
    launcher = work / 'launcher.sh'
    with open(launcher, 'w', newline='\n') as handle:   # LF only: bash fails on a CRLF script
        handle.write('''#!/bin/sh
case "$*" in
  *unit_0004.cpp*)
    if [ ! -f "$STATE_DIR/unit4-crashed-once" ]; then
      : > "$STATE_DIR/unit4-crashed-once"
      echo "PLEASE submit a bug report to https://github.com/llvm/llvm-project/issues/ and include the crash backtrace." >&2
      echo "Stack dump:" >&2
      echo "clang++: error: clang frontend command failed due to signal (use -v to see invocation)" >&2
      exit 1
    fi ;;
esac
exec "$@"
''')
    env = dict(os.environ, STATE_DIR=posix(work), CLANG_CRASH_DIAGNOSTICS_DIR=posix(work), PS2_JOBS='2')
    env.pop('PS2_LOWOPT', None)

    def configure(build):
        flags = ['-DCMAKE_BUILD_TYPE=Release', '-DGEN=' + posix(gen), '-DLOWOPT=' + posix(root / 'cmake/lowopt.cmake'),
                 '-DCMAKE_CXX_COMPILER=' + posix(cxx), '-DCMAKE_CXX_COMPILER_LAUNCHER=' + posix(bash) + ';' + posix(launcher)]
        if x86:
            flags.append('-DCMAKE_CXX_FLAGS=-mavx2')
        subprocess.run(['cmake', '-S', posix(work), '-B', posix(build), '-G', 'Ninja', *flags], check=True, capture_output=True, env=env)

    def run_ninja(build, extra_env=None):
        """Call the compiler recovery helper; return (exit code, output)."""
        script = ('set -u; . "%s/scripts/build_units.sh"; py=("%s"); ninja_jobs="-j2"; ps2_ninja "%s" ps2run' %
                  (posix(root), posix(sys.executable), posix(build)))
        e = dict(env, **(extra_env or {}))
        r = subprocess.run([bash, '-c', script], capture_output=True, text=True, env=e)
        return r.returncode, r.stdout + r.stderr

    def run_program(build):
        exe = next((path for path in (build / 'ps2run', build / 'ps2run.exe') if path.is_file()), None)
        if exe is None:
            return False
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
        return result.returncode == 0

    # 1. the whole ladder
    build = work / 'build'
    configure(build)
    code, out = run_ninja(build)
    check('the build finishes although units crash the compiler', code == 0, out[-600:])
    check('the recovered executable computes results from every unit', run_program(build))
    check('the failure diagnostics identify the affected unit', 'unit_0002.cpp' in out, out[-800:])
    check('the output preserves the compiler crash explanation', 'Stack dump' in out or 'PLEASE submit' in out, out[:600])

    # 2. the successful recovery is usable on subsequent builds
    code2, out2 = run_ninja(build)
    check('a repeated build still produces a working executable', code2 == 0 and run_program(build), out2[-300:])

    # 3. a unit that crashes at every setting: the build stops, with the reason
    (gen / 'unit_0006.cpp').write_text('#pragma clang __debug crash\nnamespace gen { int u6() { return 6; } }\n')
    build2 = work / 'build2'
    configure(build2)
    code3, out3 = run_ninja(build2)
    check('a unit that always crashes stops the build in the end', code3 != 0, out3[-300:])
    check('... and says so', 'unit_0006.cpp crashes the compiler even at its lowest setting' in out3, out3[-500:])
    (gen / 'unit_0006.cpp').unlink()

    # 4. PS2_LOWOPT=0 keeps the old behaviour: stop at the first crash
    build4 = work / 'build4'
    configure(build4)
    code5, out5 = run_ninja(build4, {'PS2_LOWOPT': '0'})
    check('PS2_LOWOPT=0 refuses compilation requiring recovery', code5 != 0 and not run_program(build4), out5[-300:])

    # 5. a real error in the generated code is not a crash: no retry, the build stops at once
    for name in ('unit_0002.cpp', 'unit_0003.cpp'):   # only the real error is left
        (gen / name).unlink()
    (gen / 'unit_0007.cpp').write_text('namespace gen { int u7() { return missing_name; } }\n')
    build3 = work / 'build3'
    configure(build3)
    code4, out4 = run_ninja(build3)
    check('a real compile error stops the build', code4 != 0)
    check('... reports the source error and produces no executable', 'missing_name' in out4 and not run_program(build3), out4[-500:])
    (gen / 'unit_0007.cpp').unlink()

print('%d of %d checks passed' % (sum(checks), len(checks)))
sys.exit(0 if all(checks) else 1)
