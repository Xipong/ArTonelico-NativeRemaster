"""Production transfers and CLUT consumers against ordered source-byte oracles."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'


def test_production_vram_coherence(tmp_path):
    binary = tmp_path / 'vram-coherence'
    sdk = Path(os.environ.get('AT1_WGPU_ROOT', ROOT / 'third_party/webgpu-headers'))
    flags = ['-std=c++20', '-O1', '-g', '-DPS2_GPU', '-ffp-contract=off', '-pthread',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-missing-field-initializers']
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    includes = [RUNTIME / 'src', RUNTIME / 'include', RUNTIME.parent / 'engine/include',
                ROOT / 'native', sdk / 'include']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
               *['-I' + str(path) for path in includes],
               str(Path(__file__).with_name('vram_coherence_cpu.cpp')), str(GPU / 'at1_hd_textures.cpp'),
               '-o', str(binary)]
    subprocess.run(command, check=True, timeout=180)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    for mode in (0, 1, 2):
        result = subprocess.run([str(binary)], env=env | {'PS2_GPU_SUBMIT_THREAD': str(mode)},
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        assert 'inherited bytes PASS' in result.stdout
        print(result.stdout.strip())


def source_slice():
    from rendering.presentation.test_gpu_present_ack import scope
    gpu = (GPU / 'gpu.cpp').read_text()
    gs = (RUNTIME / 'src/gs/gs.cpp').read_text()
    h = (RUNTIME / 'src/gs/gs.hpp').read_text()
    chunks = [scope(h, 'enum Psm :') + ';']
    chunks += [gs[gs.index('std::uint32_t g_off32['):gs.index('void build_tables()')]]
    chunks += [scope(gs, sig) for sig in ('void build_tables()', 'void swizzle_tables(', 'std::uint32_t wrap(')]
    chunks += ['template<typename T>\n' + scope(gs, sig) for sig in ('T get(', 'void put(')]
    chunks += [scope(gs, sig) for sig in ('std::uint32_t bits_per_pixel(', 'std::uint32_t page_address(', 'std::uint32_t read_pixel(', 'void write_pixel(')]
    chunks += [scope(gpu, 'struct Range {') + ';']
    chunks += [scope(gpu, sig) for sig in ('void page_size(', 'Range pages(', 'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {', 'std::uint32_t word_at(')]
    chunks += [scope(gpu, 'struct SourceWrites {') + ' g_source_writes;']
    chunks += ['template<typename Fn>\n' + scope(gpu, 'void for_cells(')]
    chunks += [scope(gpu, sig) for sig in ('void stamp_pages(', 'void stamp_upload(', 'void reset_source_writes(')]
    chunks += [scope(gpu, 'struct CurrentClut {') + ' g_current_clut;']
    chunks += [scope(gpu, sig) for sig in (
        'bool clut_source_trackable(', 'bool clut_pages_unchanged(', 'bool current_clut_source_unchanged(',
        'bool current_clut_reusable(', 'void remember_current_clut(',
    )]
    return '\n\n'.join(chunks)


MUTATIONS = {
    'upload_stamp': ('g_source_writes.touched[block >> 5] = seq;',
                     '(void)(block + seq);', 'changed VRAM bytes retained stale page epoch'),
    'draw_stamp': ('g_source_writes.touched[q & 511u] = seq;',
                   '(void)(q + seq);', 'changed VRAM bytes retained stale page epoch'),
    'pending_batch': (' || contains_page(fb, p) || contains_page(z, p)',
                      ' || (false && contains_page(fb, p)) || (false && contains_page(z, p))',
                      'open framebuffer batch ignored'),
}


@pytest.mark.parametrize('mutation', ['baseline', *MUTATIONS])
def test_source_write_epochs(tmp_path, mutation):
    source = source_slice()
    expected_error = None
    if mutation != 'baseline':
        old, new, expected_error = MUTATIONS[mutation]
        assert source.count(old) == 1
        source = source.replace(old, new)
    (tmp_path / 'vram_coherence.inc').write_text(source)
    binary = tmp_path / 'source-write-epochs'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-I' + str(tmp_path), '-I' + str(GPU), '-I' + str(RUNTIME / 'include'), '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/rendering/source_memory/source_write_epochs_cpu.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, capture_output=True, text=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
    if expected_error is not None:
        assert run.returncode == 1, 'Negative control escaped the oracle: ' + run.stdout + run.stderr
        assert run.stderr.strip() == expected_error, run.stdout + run.stderr
        return
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] > 100000
    result['source_slice_sha256'] = hashlib.sha256(source.encode()).hexdigest()
    out = Path(os.environ.get('AGENT_OUT_DIR', tmp_path))
    out.mkdir(parents=True, exist_ok=True)
    (out / 'vram-coherence.json').write_text(json.dumps(result) + '\n')
