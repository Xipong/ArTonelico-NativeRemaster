"""Exact retail source oracle for the independent eff_1 battle particles.

Live packet bytes qualify the source and resource. Controlled source records,
not inputs guessed by inverting those packets, establish producer arithmetic.
"""
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
import sys
from zipfile import ZipFile

import pytest

from test_native_battle_pointer import HARNESS

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / 'upstream/runtime/engine'
RUNTIME = ROOT / 'upstream/runtime/runtime/include'


def case_input(tmp_path, id_=231):
    data = os.getenv('AT1_EFFECT_DATA', '')
    if not data:
        pytest.skip('requires installed retail data')
    sys.path.insert(0, str(ROOT / 'tools'))
    from artonelico_resources import read_elf_index, decompress_lzr
    from asset_registry import fp_tables
    from resource_profile import load_profile, validate_elf

    data = Path(data)
    elf = (data / 'boot.elf').read_bytes()
    profile = load_profile()
    image = validate_elf(elf, profile)
    variant, member, digest = {
        231: (1, 15, '528f7fd317dcef0003efb92c82be4f3a5164fcc1d6d5357437c2b34702b4b5bc'),
        232: (2, 17, '56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56'),
    }[id_]
    asset = f'res/TIM/effect/eff_{variant}.tm2'
    texture_id, _, name = struct.unpack_from('<3I', elf, image.offset(0x4373a0+12*(id_-231), 12))
    assert texture_id == id_ and image.cstring(name, 64) == asset.encode()+b'\0'
    rpk = data / 'assets/RPK.BIN'
    roots = read_elf_index(elf, rpk.stat().st_size)
    ordinal, pack, _, _, members = next(x for x in fp_tables(elf, roots, profile) if x[1].name == 'fpack/effect.fp')
    eff = members[member]
    assert ordinal == 2490 and eff.name == asset+'.lzr'
    with rpk.open('rb') as f:
        f.seek(pack.offset + eff.offset)
        tim = decompress_lzr(f.read(eff.size), maximum_size=1 << 20)
    assert len(tim) == 0x4440 and sha256(tim).hexdigest() == digest
    texture = tmp_path / f'eff{variant}.tm2'
    texture.write_bytes(tim)
    return data / 'boot.elf', texture, tim


def test_qualifying_capture(tmp_path):
    archive = os.getenv('AT1_HYPNOS_CENSUS_ZIP', '')
    if not archive:
        pytest.skip('requires the retained Hypnos live census')
    _, _, tim = case_input(tmp_path)
    transfers, words = {}, {}
    with ZipFile(archive) as z:
        assert sha256(z.read('present_30525.png')).hexdigest() == 'e429f8e829ceb6764fc3cf46e1a79583d5dc24f32928ee5d7f3fe26b172dd4ec'
        lines = z.read('native.log').decode().splitlines()
    assert [x for x in lines if x.startswith('[hypnos-limit]')] == [
        '[hypnos-limit] ee=30528 records=32300 omitted_qwc=506 coverage_complete=false']
    for line in lines:
        if line.startswith('[hypnos-transfer]'):
            _, f, i, ch, addr, n, *_ = line.split()
            tid = int(i[3:]); transfers[tid] = (int(f[3:]), int(ch[3:]), int(addr[5:], 16), int(n[4:]))
            words[tid] = []
        elif line.startswith('[hypnos-q]'):
            _, tid, i, raw, lo, hi = line.split()
            w = words[int(tid)]
            assert int(i) == len(w)
            w.append((bytes.fromhex(raw), lo, hi))
    assert len(transfers) == 70 and sum(t[3] for t in transfers.values()) == 32300
    assert all(len(words[k]) == x[3] for k, x in transfers.items())
    assert transfers[6] == (30522, 2, 0xaf0c10, 6) and transfers[9] == (30522, 2, 0xaf0c70, 6)
    assert b''.join(w[0] for w in words[7]) == tim[0x40:0x4040]
    assert b''.join(w[0] for w in words[10]) == tim[0x4040:0x4440]
    strips = 0
    tag = struct.pack('<QQ', 0xa0ba400000008001, 0xffffff4343434316)
    for tid in (29, 30, 37, 38):
        assert transfers[tid][0] == 30525
        rows = words[tid]
        for i in range(len(rows)-10):
            if rows[i][0] != tag or struct.unpack_from('<Q', rows[i+1][0])[0] != 0x20059705dd30b740:
                continue
            rgba = struct.unpack('<4I', rows[i+2][0])
            assert rgba[:3] == (70, 20, 150) and rgba[3] > 0
            for r, line in zip(rows[i+4:i+11:2], (3273, 3289, 3306, 3320), strict=True):
                assert r[1] == f'unit_0018.cpp:{line}:5:ff:001626e8:01ff03a0:30525'
                assert struct.unpack_from('<I', r[0], 12)[0] == 4080
            strips += 1
    assert strips == 68


def source_fixture(tmp_path):
    generated = os.getenv('AT1_SYSTEM_MENU_GENERATED', '')
    if not generated:
        pytest.skip('requires pinned original generated AOT')
    elf, texture, _ = case_input(tmp_path)

    def span(name, digest, first, after):
        raw = (Path(generated) / name).read_bytes()
        assert sha256(raw).hexdigest() == digest
        s = raw.decode('ascii')
        anchors = [s.index(f'\nL_{pc:08X}:\n') for pc in (first, after)]
        return s[slice(*anchors)]

    leaf = span('unit_0018.cpp', 'f2ccf6590ec6eee1fbdaeafbf409add7e93518990d2cc64007bc2558c4bc5def',
                0x1622bc, 0x162878)
    assert sha256(leaf.encode()).hexdigest() == '37f4c9f9d6aed9be71fbb271a0693ab5728c7706a3364f5682e15b49e92f0f22'
    assert leaf.count('\nL_001626E8:\n') == 1
    leaf = leaf.replace('\nL_001626E8:\n', '\nL_001626E8:\n    check_staging(c);\n')
    direct = span('unit_0018.cpp', 'f2ccf6590ec6eee1fbdaeafbf409add7e93518990d2cc64007bc2558c4bc5def',
                  0x1635e4, 0x16369c)
    assert sha256(direct.encode()).hexdigest() == '792cbb0c937205ce6f9401b3dedfe9e74e6b9e42f3ac94bf1dc348aa74cdb011'
    sorter = span('unit_000B.cpp', 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
                  0x12f940, 0x12f95c)
    cosf = span('unit_00B2.cpp', '7be5e4f0af48c0b6ef4662fd2a19899558e6ca45e598233737b358910fafe67e',
                0x3cae98, 0x3caf48)
    kernel = span('unit_00B3.cpp', '8f37e86dfe21f70054cca053e59cf824c8a0eb4465d092b60b13e12c987451c8',
                  0x3cf198, 0x3cf2e8)
    from instrument_authored_effect_units import graph_unit, body
    name = 'unit_0018.cpp'
    hooked = graph_unit(name, (Path(generated) / name).read_text(encoding='ascii'))
    # Start at the real slot/recipe choice, keep publication and the actual
    # age/type stores. Trap the other recipe and unrelated simulation branches.
    spawn = body(hooked, 0x162b24, 0x1631c4)
    type_store = '    st32((c.r[20].w[0] + 4u), c.r[15].w[0]);\n'
    assert spawn.count(type_store) == 1
    spawn = spawn[:spawn.index(type_store)+len(type_store)] + 'return;\nL_001630DC: std::abort();\n'
    advance = body(hooked, 0x16328c, 0x1633fc)
    descriptor = '    set32(c.r[13], ld32((c.r[16].w[0] + 28u)));\n'
    assert advance.count(descriptor) == 1
    advance = advance[:advance.index(descriptor)] + 'std::abort();\n'
    age = body(hooked, 0x1633fc, 0x163428)
    attachment = '    set32(c.r[15], ld32((c.r[16].w[0] + 24u)));\n'
    assert age.count(attachment) == 1
    advance += age[:age.index(attachment)] + 'return;\nL_00163574: return;\n'
    linked = body(hooked, 0x163540, 0x163568)
    clear = body(hooked, 0x161e5c, 0x161ec8)
    prefix = HARNESS[:HARNESS.index('namespace bp=')].replace(
        'if(reg!=16)', 'if(reg==22)return c.vu0.q;if(reg!=16)', 1)
    source = tmp_path / 'battle-particle.cpp'
    source.write_text(prefix + '#include "battle_particle_source_cpu.inc"\nnamespace ps2 {\n' +
                      f'void unit_0018(Cpu &c,unsigned depth) {{{leaf}}}\n' +
                      f'void run_particle_list(Cpu &c,unsigned depth) {{{direct}}}\n' +
                      f'void run_sorter_rotated(Cpu &c,unsigned depth) {{{sorter}}}\n' +
                      ''.join(f'void {fn}(Cpu &c) {{{code}}}\n' for fn, code in (
                          ('spawn_particle', spawn), ('advance_particle', advance),
                          ('link_particle', linked), ('clear_particles', clear))) +
                      f'void unit_00B2(Cpu &c,unsigned entry,unsigned depth) {{assert(entry==278);{cosf}}}\n' +
                      f'void unit_00B3(Cpu &c,unsigned entry,unsigned) {{assert(entry==327);{kernel}}}\n}}\n')
    return source, elf, texture


def test_source_vs_original_writer(tmp_path):
    source, elf, texture = source_fixture(tmp_path)
    exe = tmp_path / 'particle'
    subprocess.run([os.getenv('AT1_EFFECT_TRACE_CXX', 'clang++'), '-std=c++20', '-O1', '-ffp-contract=off',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', RUNTIME,
                    '-I', ENGINE / 'include', '-I', ROOT / 'tests', '-I', RUNTIME.parent / 'src/gs',
                    source, RUNTIME.parent / 'src/gs/battle_particle_ingress.cpp',
                    RUNTIME.parent / 'src/at1_native_effect_assets.cpp', '-o', exe], check=True, timeout=60)
    env = {k: v for k, v in os.environ.items() if k != 'AT1_BATTLE_PARTICLE_ORDERED_QA'}
    subprocess.run([exe, elf, texture], check=True, timeout=30, env=env)


def test_ordered_particle_through_gif_and_wgpu(tmp_path):
    from concurrent.futures import ThreadPoolExecutor
    from run_pc_scene_wgpu import G, painter_sources

    source, elf, texture = source_fixture(tmp_path)
    _, texture2, _ = case_input(tmp_path, 232)
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = sdk / 'lib/libwgpu_native.so'
    if not lib.is_file():
        pytest.skip('requires existing Linux WGPU SDK')
    _, bounds, shaders, _, *renderer = painter_sources(tmp_path)
    # Keep the real queue, GIF, clocks and authored scene backend; stub only
    # host boundaries outside this bounded headless producer/painter test.
    lines = bounds.read_text().splitlines()
    a = lines.index('namespace ps2::gs::queue {')
    b = lines.index('}', a)
    bounds.write_text('\n'.join(line for i, line in enumerate(lines) if not a <= i <= b
                     and not line.startswith(('namespace ps2::gs::queue', 'namespace ps2::gif')))
                     .replace('std::uint64_t frame_count(){return 0;}', '')
                     .replace(' namespace hitch { double thread_cpu_ms(){return 0;} }', ''))
    rt = RUNTIME.parent
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_AUTHORED_SCENE_')) and k != 'AT1_BATTLE_PARTICLE_ORDERED_QA'}
    env.update(PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0',
               PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', XDG_RUNTIME_DIR=str(tmp_path))
    cxx = os.environ.get('AT1_EFFECT_TRACE_CXX', 'clang++')
    flags = ['-std=c++20', '-DPS2_GPU', '-DAT1_ORDERED_PARTICLE_FIXTURE', '-O1', '-ffp-contract=off',
             '-ffunction-sections', '-fdata-sections', '-pthread', *[f'-I{p}' for p in
             (RUNTIME, ENGINE/'include', ROOT/'tests', ROOT/'native', sdk/'include', rt/'src', rt/'src/gs')]]
    files = [source, bounds, shaders, *renderer, G/'authored_painter.cpp',
             *(rt/'src'/p for p in ('gs/gif.cpp', 'gs/queue.cpp', 'gs/battle_particle_ingress.cpp', 'at1_native_effect_assets.cpp')),
             *(ENGINE/p for p in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]

    def compile_one(src):
        out = tmp_path / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', out], check=True, timeout=180, env=env)
        return out

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, files))
    exe = tmp_path / 'ordered-particle'
    subprocess.run([cxx, *objects, lib, '-Wl,--gc-sections', f'-Wl,-rpath,{lib.parent}', '-pthread', '-o', exe],
                   check=True, timeout=120, env=env)
    subprocess.run([exe, elf, texture, texture2], check=True, timeout=45, env=env)
    for mode in ('mixed', 'original'):
        subprocess.run([exe, elf, texture, texture2], check=True, timeout=45,
                       env=dict(env, AT1_BATTLE_PARTICLE_ORDERED_QA=mode))
