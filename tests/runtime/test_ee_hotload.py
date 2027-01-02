"""Public save/load paths restore guest data under immutable ELF dispatch."""
import io
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import zlib

import pytest
from native_fixture_build import build_fixture, runtime_core, core_includes


def build_state_fixture(exe, fixture_sources, *, with_spu2=False, sanitize=False):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    sources = [*fixture_sources, project / 'tests/ee_hotload_stubs.cpp', project / 'native/at1_native_controller.cpp']
    core = runtime_core()
    sources += [runtime / 'runtime/src' / (n + '.cpp') for n in (
        'system', 'graphics_sync', 'disc')]
    sources += [core / 'runtime/src' / (n + '.cpp') for n in ('ee/hw', 'ee/kernel', 'dispatch', 'os', 'ee_interrupts')]
    sources += [project / 'native/at1_game_data_layout.cpp', runtime / 'runtime/src/render/queue.cpp']
    seam = project / 'tests/ee_pending_gcc.hpp'
    flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all'] if sanitize or os.environ.get('AT1_EE_SANITIZE') else []
    flags.append('-DAT1_STATE_FIXTURE_WITH_DISC')
    if with_spu2:
        flags.append('-DAT1_STATE_FIXTURE_WITH_SPU2')
        sources.append(core / 'runtime/src/iop/spu2.cpp')
    options = ['-std=c++20', '-O0', '-ffunction-sections', '-fdata-sections', *flags,
               '-include', str(seam), '-I' + str(runtime / 'host'),
               '-I' + str(runtime / 'engine/include'),
               '-I' + str(runtime / 'runtime/include'), '-I' + str(project / 'native'), '-I' + str(runtime / 'runtime/src'),
               *('-I' + str(path) for path in core_includes())]
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    if os.name == 'nt' and 'clang' in Path(compiler[0]).name:
        build_fixture(exe, sources[1:], compiler, options, ['-Wl,--gc-sections', '-lsynchronization'],
                      llvm_entry=sources[0], compile_timeout=360, link_timeout=360)
        return env
    command = [*compiler, *options, *map(str, sources), '-Wl,--gc-sections', '-o', str(exe)]
    build = subprocess.run(command, env=env, capture_output=True, text=True, timeout=360)
    assert build.returncode == 0, build.stdout + build.stderr
    return env


def read_thumbnail_rgb(png, width, height):
    """Verify the sidecar and decode pixels independently of the save writer."""
    from PIL import Image

    with Image.open(io.BytesIO(png), formats=('PNG',)) as image:
        assert image.size == (width, height)
        image.verify()
    # verify() consumes its input and does not decode pixel data.
    with Image.open(io.BytesIO(png), formats=('PNG',)) as image:
        rgba = image.convert('RGBA')
        assert rgba.getchannel('A').getextrema() == (255, 255), 'opaque screen capture'
        return rgba.convert('RGB').tobytes()


def test_thumbnail_oracle_accepts_equivalent_png_encoding():
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    # Two RGB pixels per row. All five filters, ancillary metadata and
    # multiple IDATs are legal; they have no effect on a saved preview.
    filtered = bytes([
        0, 10, 20, 30, 40, 50, 60,
        1, 12, 22, 32, 40, 40, 40,
        2, 88, 98, 98, 3, 3, 3,
        3, 0, 20, 35, 8, 18, 33,
        4, 10, 20, 20, 206, 176, 166,
    ])
    encoded = zlib.compress(filtered)
    prefix = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 2, 5, 8, 2, 0, 0, 0))
    first_data = prefix + chunk(b'tEXt', b'Comment\0test') + chunk(b'IDAT', encoded[:3])
    png = first_data + chunk(b'IDAT', encoded[3:]) + chunk(b'IEND', b'')
    assert read_thumbnail_rgb(png, 2, 5) == bytes([
        10, 20, 30, 40, 50, 60,
        12, 22, 32, 52, 62, 72,
        100, 120, 130, 55, 65, 75,
        50, 80, 100, 60, 90, 120,
        60, 100, 120, 10, 20, 30,
    ])
    crc_byte = len(first_data) - 1
    with pytest.raises((SyntaxError, OSError)):
        read_thumbnail_rgb(png[:crc_byte] + bytes([png[crc_byte] ^ 1]) + png[crc_byte + 1:], 2, 5)
    with pytest.raises(OSError):
        read_thumbnail_rgb(png[:len(first_data) + 10], 2, 5)


def test_ee_hotload(tmp_path):
    project = Path(__file__).resolve().parents[2]
    exe = tmp_path / 'ee-hotload'
    env = build_state_fixture(exe, [project / 'tests/ee_hotload.cpp'])
    result = subprocess.run([str(exe), str(tmp_path / 'synthetic.state')], env=env,
                            capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'hot-load: 0 failed' in result.stdout
    assert any('[state] cannot load: PS2STATE v66' in line and 'memory card' in line
               for line in result.stderr.splitlines())
    png = (tmp_path / 'synthetic.state.png').read_bytes()
    assert read_thumbnail_rgb(png, 16000, 2) == b'\x11\x22\x33' * (16000 * 2)


def test_quick_file_writer_bounded_shutdown(tmp_path):
    project = Path(__file__).resolve().parents[2]
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    cpp = tmp_path / 'file-worker.cpp'
    cpp.write_text(r'''
#include "ps2/quick_file_worker.hpp"
#include <cassert>
#include <future>
#include <memory>
#include <vector>

int main() {
    using Worker=ps2::quick::Worker;
    Worker worker;
    std::promise<void> entered, release;
    auto ready=entered.get_future();
    auto gate=release.get_future();
    std::vector<unsigned> order;
    std::vector<std::weak_ptr<const unsigned>> payloads;
    const auto post=[&](unsigned index,bool block=false) {
        auto checkpoint=std::make_shared<const unsigned>(index);
        payloads.emplace_back(checkpoint);
        return worker.post([&,checkpoint=std::move(checkpoint),block]{
            if (block) { entered.set_value();gate.wait(); }
            order.push_back(*checkpoint);
        });
    };
    assert(worker.available() && post(0,true));
    ready.wait();
    for (unsigned index=1;index<Worker::capacity;++index)
        assert(worker.available() && post(index));
    // The active write owns one slot, not just entries waiting in the FIFO.
    assert(!worker.available());
    for (const auto &payload:payloads) assert(!payload.expired());
    assert(!post(Worker::capacity) && payloads.back().expired());
    // A real blocked write cannot force the shutdown caller into join().
    assert(!worker.stop_for(10));
    assert(!worker.available() && !post(Worker::capacity) && payloads.back().expired());
    for (unsigned index=0;index<Worker::capacity;++index)
        assert(!payloads[index].expired());
    release.set_value();
    assert(worker.drain(2000));
    assert(order.size()==Worker::capacity);
    for (unsigned index=0;index<Worker::capacity;++index) assert(order[index]==index);
    for (const auto &payload:payloads) assert(payload.expired());
    assert(worker.stop_for(2000));
    assert(!worker.available() && !post(Worker::capacity) && payloads.back().expired());
}
''')
    exe = tmp_path / 'file-worker'
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I' + str(project / 'upstream/runtime/runtime/include'),
                    '-I' + str(runtime_core() / 'runtime/include'),
                    str(cpp), '-o', str(exe)], check=True, timeout=30)
    subprocess.run([str(exe)], check=True, timeout=5)
