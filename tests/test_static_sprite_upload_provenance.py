"""Real upload/copy/state/producer ownership hooks, with the existing fake WebGPU boundary.

This proves host provenance and command ordering, not GPU shader pixels. The
separate title WGPU regression covers rendering. No game assets are needed.
"""
from pathlib import Path
import os
import subprocess
from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]


def test_real_static_sprite_upload_provenance(tmp_path):
    fixture = (ROOT / 'tests/gpu_upload_batch_cpu.cpp').read_text()
    # Keep production gpu.cpp intact. This ownership test observes native scene
    # notifications but does not create/encode an additional native framebuffer.
    notifications = [
        'void scene_batch(const SceneBatch &, bool, std::uint32_t, std::span<const std::uint32_t>)',
        'void scene_writer(std::uint64_t, std::uint64_t, std::uint32_t, const std::uint32_t *, SceneUploadParams)',
        'void scene_begin_uploads()', 'void scene_end_uploads()',
        'void scene_seal(WGPUBuffer, std::uint32_t)', 'void scene_reset()',
        'void scene_position(std::uint32_t)',
    ]
    for signature in notifications:
        old = signature + ' { fake::forbidden(); }'
        assert fixture.count(old) == 1, signature
        fixture = fixture.replace(old, signature + ' {}')
    # The shared fake implements an actual prepare/encode lifecycle for a
    # separate mixed-scene case. This provenance fixture records no native op.
    for signature in ('void scene_prepare(WGPUBuffer)', 'void scene_submitted()'):
        old = scope(fixture, signature)
        fixture = fixture.replace(old, signature + ' {}', 1)
    code = ('#define main upload_fixture_main\n' + fixture + '\n#undef main\n' +
            (ROOT / 'tests/static_sprite_upload_provenance_cpu.inc').read_text())
    cpp, exe = tmp_path / 'sprite-upload-provenance.cpp', tmp_path / 'sprite-upload-provenance'
    cpp.write_text(code)
    runtime = ROOT / 'upstream/runtime'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
        '-Wno-missing-field-initializers', '-pthread',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(runtime / 'runtime/src'), '-I' + str(runtime / 'runtime/include'),
        '-I' + str(ROOT / 'tests/vendor/wgpu-native/include'), str(cpp),
        str(runtime / 'runtime/src/gs/gpu/at1_hd_textures.cpp'), '-o', str(exe),
    ], check=True, timeout=180)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_SUBMIT_THREAD='0', ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
    subprocess.run([str(exe)], check=True, timeout=45, env=env)
