"""Asset-free canonical film output, native seals and immutable bank holds on Vulkan.

Uses deterministic YUV and the checked-in record-35 source contract, not
retail playback or ELF/SFD provenance.
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
from types import SimpleNamespace

import pytest


def test_native_film_seals_and_bank_holds(tmp_path):
    sdk_name = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_name:
        pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK for native Vulkan readback')
    library = (Path(sdk_name) / 'lib/libwgpu_native.so').resolve(strict=True)
    import numpy as np
    from run_fmv_whole_frame_wgpu import build, ipu_rgb, verify_native

    # Populate the existing harness's input format, not a captured retail
    # movie. The real capture/replay predicates still validate every field.
    width, height = 640, 448
    record, path = 35, 0x00990910
    words = struct.pack('<6I', record, path, 0, 0x3F800000, 0x3F800000, 0)
    name = b'movie/AT_OP01.sfd'.ljust(24, b'\0')
    strips = []
    for index in range(40):
        descriptor = [0] * 21
        descriptor[:4] = [128] * 4
        descriptor[4:6] = [8, 8]
        descriptor[8:10] = [1728 * 16 + index * 256, 1824 * 16]
        descriptor[12:14] = [264, height * 16 + 8]
        descriptor[16:18] = [1728 * 16 + (index + 1) * 256, (1824 + height) * 16]
        descriptor[20] = 6
        strips.append(struct.pack('<21I', *descriptor))
    y, x = np.indices((height, width))
    luma = (32 + (x // 8 * 7 + y // 8 * 11) % 192).astype(np.uint8)
    y, x = np.indices((height // 2, width // 2))
    cb = (64 + (x // 8 * 5 + y // 8 * 3) % 128).astype(np.uint8)
    cr = (64 + (x // 8 * 3 + y // 8 * 7) % 128).astype(np.uint8)
    planes = tuple(plane.ravel() for plane in (luma, cb, cr))
    source = words + name + b''.join(strips) + b''.join(plane.tobytes() for plane in planes)
    (tmp_path / 'source.bin').write_bytes(source)

    binary, binding = build(SimpleNamespace(work_dir=tmp_path, wgpu_library=library, internal_scale=1))
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1',
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0',
               XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'))
    result = subprocess.run([binary, tmp_path], env=env, capture_output=True, text=True, timeout=240)
    (tmp_path / 'native-film.stdout').write_text(result.stdout)
    (tmp_path / 'native-film.stderr').write_text(result.stderr)
    assert result.returncode == 0 and 'Validation Error' not in result.stderr, result.stdout + result.stderr
    assert 'PASS FMV entry repeated exact prior wide RGBA' in result.stdout
    assert 'PASS exact classic hold across unrelated writes' in result.stdout

    # The packed scanout still reads canonical VRAM when the native bank
    # cannot be shown. Check that the ordered whole-image draw published the
    # same pixels as the original strips, not just that the native seal did.
    for suffix in ('.rgba', '-blit.rgba'):
        strips = (tmp_path / f'point-legacy{suffix}').read_bytes()
        whole = (tmp_path / f'point-whole{suffix}').read_bytes()
        assert strips and whole == strips, f'whole-frame point scanout differs from strips: {suffix}'

    # This independent oracle checks all eight native targets, both banks,
    # source holds and the final 4:3 resolve. The C++ fixture additionally
    # requires texture-backed non-film holds and checks their revocation.
    native = verify_native(tmp_path, ipu_rgb(planes, width, height))
    assert len(native) == 8
    report = {'scope': 'native film seals and bank holds; deterministic synthetic source, not retail playback',
              'source_sha256': hashlib.sha256(source).hexdigest(), 'source_binding': binding,
              'native_pixel_oracles': native}
    (tmp_path / 'native-film-holds.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Native film seals: 8 pixel oracles; exact wide/classic texture holds and refusal controls passed')
