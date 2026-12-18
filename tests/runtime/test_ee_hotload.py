"""Public save/load paths restore guest data under immutable ELF dispatch."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import zlib


def build_state_fixture(exe, fixture_sources, *, with_spu2=False, sanitize=False):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    sources = [*fixture_sources, project / 'tests/ee_hotload_stubs.cpp', project / 'native/at1_native_controller.cpp']
    sources += [runtime / ('runtime/src/' + n + '.cpp') for n in ('hw', 'kernel', 'system', 'dispatch', 'os', 'graphics_sync')]
    sources += [runtime / 'runtime/src/render/queue.cpp']
    seam = project / 'tests/ee_pending_gcc.hpp'
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if sanitize or os.environ.get('AT1_EE_SANITIZE') else []
    if with_spu2:
        flags.append('-DAT1_STATE_FIXTURE_WITH_SPU2')
        sources.append(runtime / 'runtime/src/iop/spu2.cpp')
    command = [*compiler, '-std=c++20', '-O0', '-ffunction-sections', '-fdata-sections', *flags,
               '-include', str(seam), '-I' + str(runtime / 'host'),
               '-I' + str(runtime / 'engine/include'),
               '-I' + str(runtime / 'runtime/include'), '-I' + str(project / 'native'), '-I' + str(runtime / 'runtime/src'),
               *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)]
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    build = subprocess.run(command, env=env, capture_output=True, text=True, timeout=360)
    assert build.returncode == 0, build.stdout + build.stderr
    return env


def test_ee_hotload(tmp_path):
    project = Path(__file__).resolve().parents[2]
    exe = tmp_path / 'ee-hotload'
    env = build_state_fixture(exe, [project / 'tests/ee_hotload.cpp'])
    result = subprocess.run([str(exe), str(tmp_path / 'synthetic.state')], env=env,
                            capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'hot-load: 0 failed' in result.stdout
    png = (tmp_path / 'synthetic.state.png').read_bytes()
    assert png[:8] == b'\x89PNG\r\n\x1a\n'
    assert png[37:41] == b'IDAT'
    end = 41 + int.from_bytes(png[33:37], 'big')
    assert zlib.crc32(png[37:end]) == int.from_bytes(png[end:end + 4], 'big')
    assert zlib.decompress(png[41:end]) == (b'\0' + b'\x11\x22\x33' * 16000) * 2


def test_quick_file_writer_bounded_shutdown(tmp_path):
    project = Path(__file__).resolve().parents[2]
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    cpp = tmp_path / 'file-worker.cpp'
    cpp.write_text(r'''
#include "ps2/quick_file_worker.hpp"
#include <cassert>
#include <future>
#include <vector>

int main() {
    ps2::quick::Worker worker;
    std::promise<void> entered, release;
    auto ready=entered.get_future();
    auto gate=release.get_future();
    std::vector<int> order;
    assert(worker.post([&]{ entered.set_value(); gate.wait(); order.push_back(1); }));
    ready.wait();
    assert(worker.post([&]{ order.push_back(2); }));
    assert(worker.post([&]{ order.push_back(3); }));
    assert(!worker.available());
    assert(!worker.post([&]{ order.push_back(99); }));
    // A real blocked write cannot force the shutdown caller into join().
    assert(!worker.stop_for(10));
    assert(!worker.post([&]{ order.push_back(100); }));
    release.set_value();
    assert(worker.stop_for(1000));
    assert((order==std::vector<int>{1,2,3}));
}
''')
    exe = tmp_path / 'file-worker'
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I' + str(project / 'upstream/runtime/runtime/include'),
                    str(cpp), '-o', str(exe)], check=True, timeout=30)
    subprocess.run([str(exe)], check=True, timeout=5)
