"""Native bank-8 source math, CALL ownership and accepted-raster retirement.

The source witness needs only the pinned ELF, not an installed model or game
launch. Synthetic HiP inputs exercise the real retail VU program. This does
not assert that the admitted material appears in a particular retail scene.
"""
import hashlib
import os
from pathlib import Path
import subprocess
import re
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


def compile_test(tmp_path, source, *extra):
    output = tmp_path / Path(source).stem
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-mavx2', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-label', '-Wno-unused-variable', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I', RUNTIME / 'runtime/include', '-I', RUNTIME / 'engine/include',
        '-I', RUNTIME / 'runtime/src/gs', '-I', ROOT / 'tests', '-I', tmp_path,
        ROOT / 'tests' / source, *extra, '-o', output,
    ], check=True, timeout=120)
    return output


def run(binary):
    result = subprocess.run([binary], capture_output=True, text=True,
                            env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'}, timeout=30)
    assert result.returncode == 0, result.stderr
    print(result.stdout.strip())


def test_native_model_direct_cpu(tmp_path):
    run(compile_test(tmp_path, 'native_model_direct_cpu.cpp'))


def bank8_source(tmp_path):
    from test_native_vu_source_audit import Elf, ELF_SHA, upload_code
    path = os.environ.get('AT1_ELF')
    if not path:
        pytest.skip('pinned source witness requires AT1_ELF')
    elf = Path(path).read_bytes()
    assert hashlib.sha256(elf).hexdigest() == ELF_SHA
    code = upload_code(Elf(elf), 0x3E4190)
    assert len(code) == 1568
    compiler = tmp_path / 'vurecomp'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-I', RUNTIME / 'runtime/include',
        RUNTIME / 'recomp/vurecomp.cpp', RUNTIME / 'recomp/vurecomp_gen.cpp', '-o', compiler,
    ], check=True, timeout=100)
    original = tmp_path / 'private-vu'; original.mkdir()
    # vurecomp independently verifies each program key against the actual
    # reachable retail instructions; these files never enter the repository.
    for filename in ('172364f86d5a30dc_0000.bin', 'd47dfedc2e725057_00c8.bin'):
        (original / filename).write_bytes(code.ljust(16384, b'\0'))
    generated = tmp_path / 'private-generated'
    subprocess.run([compiler, original, generated], check=True, timeout=20)
    return generated / 'vu1_000.cpp'


def test_native_model_direct_pinned_vu(tmp_path):
    run(compile_test(tmp_path, 'native_model_direct_vu.cpp', bank8_source(tmp_path)))


def source_shape(tmp_path):
    from native_model_shape_extract import UNIT_SHA256, SPANS
    generated = os.environ.get('AT1_GENERATED')
    if not generated:
        pytest.skip('source Shape witness requires raw AT1_GENERATED')
    texts = {u: (Path(generated)/f'unit_{u}.cpp').read_text('ascii') for u in UNIT_SHA256}
    for unit, digest in UNIT_SHA256.items():
        assert hashlib.sha256(texts[unit].encode()).hexdigest() == digest
    sys.path.insert(0, str(ROOT/'tools'))
    try:
        from instrument_native_model_author_units import transform
        hooked = transform('unit_008D.cpp',texts['008D'].encode()).decode()
    finally:
        sys.path.pop(0)
    extra = [('source_flush','008B',0x32eb28,0x32ec00),
             ('end_tag','008B',0x32e298,0x32e2f8),
             ('finish_chain','008B',0x32e538,0x32e668),
             ('shape_packets_native','hooked',0x337da0,0x337f60)]
    texts['hooked'] = hooked
    result = []
    for name, unit, start, end in [*SPANS,*extra]:
        text = texts[unit]
        body = text[text.index(f'L_{start:08X}:\n'):text.index(f'L_{end:08X}:\n')]
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}', r'shape_call(c, \1);', body)
        assert 'depth' not in body
        assert set(re.findall(r'goto (L_[0-9A-F]+)',body)) <= set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        result.append(f'namespace {name} {{ using namespace ps2; void run(Cpu &c) {{\n'+body+'} }\n')
    (tmp_path/'direct_shape_aot.inc').write_text(''.join(result))


def test_native_model_direct_source_call(tmp_path):
    source_shape(tmp_path)
    run(compile_test(tmp_path, 'native_model_direct_ingress.cpp', '-DAT1_NATIVE_MODEL_CUTOVER=1',
                     RUNTIME/'runtime/src/at1_native_model_ingress.cpp'))


def test_native_model_direct_source_gs(tmp_path):
    from test_battle_hse_gif import source
    text = source().split('#include "gpu/setup.hpp"', 1)[0]
    key = 'void draw(State &s,const Vertex *vertices,int needed) {'
    assert text.count(key) == 1
    text = text.replace(key, 'unsigned model_raster_kicks{};\n'+key+'\n    ++model_raster_kicks;')
    from test_gpu_present_ack import scope
    owner = (RUNTIME/'runtime/src/gs/gs.cpp').read_text()
    admission = scope(owner, 'static bool draw_native_model(')
    text += '''\n#include "native_model_direct_fixture.hpp"
namespace ps2::gs {
bool native_model_boundary(){return true;}
namespace gpu {
unsigned model_target_calls{};
bool model_target_accept=true;
bool draw_authored_scene_for_target(const at1::effect_author::Group &,std::uint64_t frame,std::uint64_t zbuf) {
    direct_fixture::check(frame==g_state.ctx[0].frame && zbuf==g_state.ctx[0].zbuf,"source target changed");
    ++model_target_calls;return model_target_accept;
}
}
'''+admission+'\n}\n'
    unit = tmp_path/'source-gs.cpp'
    unit.write_text(text+'\n#include "native_model_direct_gs.inc"\n')
    run(compile_test(tmp_path, unit, '-DPS2_GPU', '-DAT1_NATIVE_MODEL_VU_LIBRARY', '-Wno-unused-function',
        '-I', RUNTIME/'runtime/src', '-I', ROOT/'native',
        ROOT/'tests/native_model_direct_vu.cpp', bank8_source(tmp_path)))


def test_native_model_direct_vulkan(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        pytest.skip('requires pinned Linux WGPU SDK and Vulkan adapter')
    sdk = Path(sdk_root).resolve()
    library = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    engine = RUNTIME/'engine'
    binary = compile_test(tmp_path, 'native_model_direct_wgpu.cpp',
        '-DAT1_NATIVE_MODEL_VU_LIBRARY', '-I', sdk/'include',
        ROOT/'tests/native_model_direct_vu.cpp', bank8_source(tmp_path),
        *(engine/name for name in ('wgpu_scene.cpp','wgpu_effect.cpp','effect_wave.cpp','hse_geometry.cpp')),
        library, f'-Wl,-rpath,{library.parent}', '-pthread')
    runtime=tmp_path/'runtime';runtime.mkdir(mode=0o700)
    result=subprocess.run([binary],capture_output=True,text=True,timeout=90,
        env={**os.environ,'XDG_RUNTIME_DIR':str(runtime),'XDG_CACHE_HOME':str(tmp_path/'cache'),
             'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
    assert result.returncode==0,result.stdout+result.stderr
    print(result.stdout.strip())


def test_native_model_direct_actual_dmac(tmp_path):
    run(compile_test(tmp_path, 'native_model_direct_dmac.cpp', '-DAT1_NATIVE_MODEL_CUTOVER',
        '-Wno-unused-parameter', '-I', RUNTIME/'runtime/src', '-I', ROOT/'native',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
        RUNTIME/'runtime/src/dmac.cpp', RUNTIME/'runtime/src/gs/queue.cpp'))


def test_native_model_direct_queue_capture(tmp_path):
    """Run the production observer order against real owned-byte queue items."""
    from test_gpu_present_ack import scope
    gs = (RUNTIME/'runtime/src/gs/gs.cpp').read_text()
    gif = (RUNTIME/'runtime/src/gs/gif.cpp').read_text()
    body = scope(gs, 'Rendered render_pending(')
    start = body.index('        // Metadata without a guest packet')
    end = body.index('#ifdef PS2_GPU\n        if (g_new_game_scratch.image', start)
    fixture = (ROOT/'tests/native_model_direct_queue.cpp').read_text()
    fixture = fixture.replace('/* ACTUAL_BOUNDARIES */', '\n'.join([
        scope(gs, 'bool qmap_side_only_ready() {'),
        scope(gs, 'static bool native_model_boundary() {'),
        scope(gs, 'static void replay_native_model_packet('),
    ]))
    fixture = fixture.replace('/* ACTUAL_RENDER_PREFIX */', body[start:end])
    fixture = fixture.replace('/* ACTUAL_SIDE_READER */', scope(gs, 'case queue::kQmapSides: {'))
    fixture = fixture.replace('/* ACTUAL_SIDE_RENDER */', scope(gif, 'void render_side_only_queued('))
    unit = tmp_path/'model-queue.cpp'
    unit.write_text(fixture)
    run(compile_test(tmp_path, unit, '-DAT1_NATIVE_MODEL_CUTOVER', '-DPS2_GPU',
        '-I', RUNTIME/'runtime/src', '-pthread', RUNTIME/'runtime/src/gs/queue.cpp'))
