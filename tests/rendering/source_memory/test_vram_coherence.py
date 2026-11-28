"""Production cache identity versus the CPU GS byte oracle, without a GPU SDK.

Inspired by Grandia3-OpenSkies' explicit block ownership and differential
renderer checks. No Grandia source is copied. Extracted code stays production
code, not a separately maintained implementation of the cache algorithm.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import json
import os
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'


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
    chunks += [scope(gpu, sig) for sig in ('void page_size(', 'Range pages(', 'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {', 'std::uint32_t word_at(', 'std::uint64_t mix64(')]
    chunks += [scope(gpu, 'struct Identities {') + ' g_id;']
    chunks += [scope(gpu, sig) for sig in ('std::uint64_t fresh_id()', 'inline std::uint64_t block_id(', 'void stamp_pages(')]
    chunks += ['template<typename Fn>\n' + scope(gpu, 'void for_cells(')]
    chunks += [scope(gpu, sig) for sig in ('void everything_fresh()', 'void id_upload(', 'void id_clut(')]
    chunks += [scope(gpu, 'struct CurrentClut {') + ' g_current_clut;']
    chunks += [scope(gpu, sig) for sig in (
        'bool clut_source_trackable(', 'bool clut_pages_unchanged(', 'bool current_clut_source_unchanged(',
        'bool current_clut_reusable(', 'void remember_current_clut(', 'std::uint64_t palette_id(',
    )]
    return '\n\n'.join(chunks)


MUTATIONS = {
    'upload_stamp': ('g_id.touched[b >> 5] = g_id.block_write[b >> 5] = g_id.seq;',
                     'g_id.block_write[b >> 5] = g_id.seq;', 'stale palette accepted after source upload'),
    'draw_stamp': ('g_id.page_seq[p] = g_id.touched[p] = ++g_id.seq;',
                   'g_id.page_seq[p] = ++g_id.seq;', 'changed page not stamped'),
    'pending_batch': (' || contains_page(fb, p) || contains_page(z, p)',
                      ' || (false && contains_page(fb, p)) || (false && contains_page(z, p))',
                      'open framebuffer batch ignored'),
    'palette_history': ('std::array<std::uint64_t, 32> next = g_id.slot[rec[0] % kClutSlots];',
                        'std::array<std::uint64_t, 32> next = {};', 'CLUT inheritance or wrap mismatch'),
}


@pytest.mark.parametrize('mutation', ['baseline', *MUTATIONS])
def test_production_vram_coherence(tmp_path, mutation):
    source = source_slice()
    expected_error = None
    if mutation != 'baseline':
        old, new, expected_error = MUTATIONS[mutation]
        assert source.count(old) == 1
        source = source.replace(old, new)
    (tmp_path / 'vram_coherence.inc').write_text(source)
    binary = tmp_path / 'vram-coherence'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-I' + str(tmp_path), '-I' + str(GPU), '-I' + str(RUNTIME / 'include'), '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/rendering/source_memory/vram_coherence_cpu.cpp'), '-o', str(binary)]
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
