#!/usr/bin/env python3
"""CPU A/B of a private gpu.cpp variant; no game, window or GPU driver.

Run in agent-storage. --emit DIRECTORY makes only a private gpu.cpp overlay
in DIRECTORY for the Windows QA owner; never points into the live checkout.
Without --emit, run the fixture and retain out/clut-locale-reuse.json.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime')).resolve()
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'tests/vendor/wgpu-native')).resolve()
SRC = RUNTIME / 'runtime/src'
GPU = SRC / 'gs/gpu'


def variant(source: str) -> str:
    def replace(old: str, new: str) -> None:
        nonlocal source
        if source.count(old) != 1:
            raise ValueError(f'production source seam moved: {old}')
        source = source.replace(old, new, 1)

    replace('bool observe_locale_clut() {', '''// Private QA variant: the public launcher scrubs inherited PS2_* but
// preserves AT1_QA_CLUT_LOCALE_REUSE. Still require --qa-clut-observe.
bool apply_locale_clut() {
    static const bool enabled = os::env("AT1_QA_CLUT_LOCALE_REUSE") == "1";
    return enabled;
}
std::uint64_t g_locale_clut_reused = 0, g_locale_clut_full = 0;

bool observe_locale_clut() {''')
    replace('bool candidate = observe && !pending_image', '''// Deliberately narrower than the existing observer: proved CT32 palette
    // source and ordinary T4/T8, not high-index or 16-bit formats.
    bool candidate = observe && cpsm == PSMCT32 && (psm == PSMT4 || psm == PSMT8) &&
                     !pending_image''')
    replace('    bool full = false;\n    std::uint32_t full_loads', '''    const auto mirrors_unchanged = [] {
        return g_current_clut.hd == g_hd.palette_observation() &&
               g_current_clut.battle == g_battle_probe.palette_observation();
    };
    if (candidate && apply_locale_clut() && mirrors_unchanged()) {
        // The ordinary path may install a just-published catalogue. Keep
        // that side effect and compare the stamps again before eliding work.
        // On refusal, bind again at the original point after any queue cut.
        hd_bind_sources();
        if (mirrors_unchanged()) {
            ++g_clut_reused;
            ++g_locale_clut_reused;
            return;
        }
    }
    bool full = false;
    std::uint32_t full_loads''')
    replace('        full = true;\n        if (auto *work=GifWork::active) ++work->clut_full;', '''        full = true;
        g_locale_clut_full += observe;
        if (auto *work=GifWork::active) ++work->clut_full;''')
    replace('    const bool would_reuse = candidate && g_current_clut.hd == g_hd.palette_observation() &&\n'
            '                            g_current_clut.battle == g_battle_probe.palette_observation();',
            '    const bool would_reuse = candidate && mirrors_unchanged();')
    replace('void texflush() { ++g_texflushes; }', '''void texflush() {
    ++g_texflushes;
    if (!g_current_clut.legacy) g_current_clut.valid = false;
}''')
    replace('void reset_downloads(bool cancel_pending) {', '''void reset_downloads(bool cancel_pending) {
    // Called by hard and soft GS reset, backend recreation and state-load.
    if (!g_current_clut.legacy) g_current_clut.valid = false;''')
    replace('    std::fprintf(stderr, "[gpu] CLUT: ', '''    if (observe_locale_clut())
        std::fprintf(stderr, "[qa-clut-locale] mode=%s requests=%llu reused=%llu full=%llu\\n",
            apply_locale_clut() ? "reuse" : "shadow", static_cast<unsigned long long>(g_clut_requests),
            static_cast<unsigned long long>(g_locale_clut_reused), static_cast<unsigned long long>(g_locale_clut_full));
    std::fprintf(stderr, "[gpu] CLUT: ''')
    return source


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--emit', type=Path, help='only write gpu.cpp in this private agent-storage directory')
    args = parser.parse_args()
    run = Path(os.environ['AGENT_RUN_DIR']).resolve()
    out = Path(os.environ['AGENT_OUT_DIR'])
    overlay = args.emit.resolve() if args.emit else Path(os.environ['AGENT_OBJ_DIR']) / 'overlay/gs/gpu'
    if not overlay.is_relative_to(run) or overlay.is_relative_to(PROJECT) or overlay.is_relative_to(RUNTIME):
        parser.error('gpu.cpp output must be inside this agent-storage run, not a source tree')
    source = GPU / 'gpu.cpp'
    overlay.mkdir(parents=True, exist_ok=True)
    applied = overlay / 'gpu.cpp'
    with applied.open('x') as f:
        f.write(variant(source.read_text()))
    if args.emit:
        print(f'{applied} sha256={sha(applied)}')
        return

    binary = out / 'clut-locale-reuse-cpu'
    flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
             '-Wno-missing-field-initializers', '-pthread']
    if os.environ.get('AT1_CLUT_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
    fixture = PROJECT / 'tests/clut_locale_reuse_cpu.cpp'
    cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
           '-I' + str(overlay.parents[1]), '-I' + str(GPU), '-I' + str(SRC),
           '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(WGPU / 'include'),
           str(fixture), str(GPU / 'at1_hd_textures.cpp'), '-o', str(binary)]
    subprocess.run(cmd, check=True, timeout=180)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(AT1_CLUT_LOCALE=str(PROJECT / 'localization/ru-opening/textures'),
               PS2_CLUT_OBSERVE_REUSE='1', PS2_HITCH_LOG='20', PS2_GPU_SUBMIT_THREAD='0')
    results = {}
    for mode in ('shadow', 'reuse'):
        result = subprocess.run([str(binary)], env=env | {'AT1_QA_CLUT_LOCALE_REUSE': str(int(mode == 'reuse'))},
                                capture_output=True, text=True, timeout=45)
        print(result.stderr, end='')
        result.check_returncode()
        results[mode] = json.loads(result.stdout)
    shadow, reuse = results.values()
    for label, baseline in shadow['checkpoints'].items():
        actual = reuse['checkpoints'][label]
        if baseline != actual:
            differing = [(i, a, b) for i, (a, b) in enumerate(zip(baseline, actual)) if a != b]
            raise AssertionError(f'{label}: A/B differs at {differing[:5]} ({len(differing)} differing values)')
    assert shadow['burst'] == {'loads': 2047, 'submits': 1, 'reuses': 0}
    assert reuse['burst'] == {'loads': 1, 'submits': 0, 'reuses': 2046}
    origin = [source, SRC / 'gs/gs.cpp', GPU / 'gs.wgsl', GPU / 'at1_hd_textures.cpp',
              GPU / 'at1_hd_textures.hpp', GPU / 'at1_hd_gpu.inc', fixture,
              PROJECT / 'tests/gpu_upload_batch_cpu.cpp', Path(__file__).resolve()]
    receipt = {'inputs': {str(p.relative_to(PROJECT)) if p.is_relative_to(PROJECT) else str(p): sha(p) for p in origin},
               'private_gpu_sha256': sha(applied), **results}
    (out / 'clut-locale-reuse.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(f"CLUT CPU A/B PASS: {len(reuse['checkpoints'])} identical checkpoints; burst {shadow['burst']} -> {reuse['burst']}")


if __name__ == '__main__':
    main()
