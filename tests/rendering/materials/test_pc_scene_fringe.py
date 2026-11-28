"""Native-only fringe recorder on the production scene/encoder/shader path."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import subprocess

import pytest
from test_pc_scene_sprite_owner import scope

P = Path(__file__).resolve().parents[3]
R = P / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'


def test_scene_fringe_owned_palette(tmp_path):
    lib = os.environ.get('AT1_WGPU_LIBRARY')
    sdk = os.environ.get('AT1_WGPU_INCLUDE')
    if not lib or not sdk:
        pytest.skip('supply AT1_WGPU_LIBRARY and AT1_WGPU_INCLUDE for offscreen Vulkan')
    assert lib is not None and sdk is not None
    lib = Path(lib).resolve(strict=True)
    cpu = (G / 'gpu.cpp').read_text()
    gs = (R / 'src/gs/gs.cpp').read_text()
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    setup = '\n'.join(scope(cpu, anchor) for anchor in ('std::uint32_t z_max(', 'std::uint32_t f2u(',
        'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {',
        'std::uint32_t make_setup('))
    flush = scope(cpu, 'void flush_batch() {')
    assert (flush.index('plan_hd(prims,&prims)')
            < flush.index('planned_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset)')
            < flush.index('hw::scene_batch(lb,') < flush.index('g_commands.push_back({kRaster,'))
    draw = scope(cpu, 'static void draw_impl(')
    assert 'append_fringe_neighbour(b,rec,q38_neighbour,std::move(fringe_proof),st);' in draw
    assert 'revalidate_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset);' in flush
    clut = scope(cpu, 'void load_clut(std::uint64_t tex0,')
    assert clut.index('fringe_before_neighbour_clut(*source,tex0)') < clut.index('flush_image()')
    hd = (G/'at1_hd_gpu.inc').read_text()
    def scopes(text, *anchors):
        return '\n'.join(scope(text, anchor) for anchor in anchors) + '\n'
    (tmp_path / 'fringe_batch_inputs.inc').write_text(
        ';\n'.join(scope(cpu, 'struct '+name+' {') for name in
                   ('Range', 'BatchFringe', 'FringeProof', 'PreOp')) + ';\n'
        + scope(cpu, 'struct Image {') + ' g_image;\n'
        + scopes(cpu, 'void page_size(', 'Range pages(') + 'template<class Visitor>\n'
        + scopes(cpu, 'void for_each_copy_write_range(')
        + '''struct Shapes : std::vector<std::uint32_t> {
           void append(const std::uint32_t *r,std::size_t n){insert(end(),r,r+n);}
         };
         struct Batch {Shapes prims;std::vector<std::uint32_t> setups;BatchFringe fringe;std::optional<FringeProof> fringe_proof;} g_batch;
         std::optional<FringeProof> g_fringe_at_tag;
         std::vector<unsigned> g_swizzle, g_commands;
         std::uint64_t g_serial=1;
         std::vector<PreOp> g_pre;
         enum class Mode {primary}; Mode g_mode=Mode::primary;
         bool g_pc_scene=true, g_profile_out=false;
         struct { bool configured=false; } g_bench;
         enum {kWhyClut,kWhyUpload,kWhyFlush} g_why;
         bool batch_conflict(const Range&,bool){return false;} // these fixture uploads do not conflict with canonical reads/targets
         void emit_all(){throw std::runtime_error("fixture unexpectedly required an early ordinary flush");}
         '''
        + scopes(hd, 'at1::hd::Location hd_locate(', 'std::uint32_t hd_write_mask(')
        + 'at1::hd::Consumer g_hd(hd_locate);\n'
        + scopes(cpu, 'static void append_batch_shape(', 'static const BatchFringe *planned_batch_marker(',
                 'static const hw::SceneFringe *planned_batch_fringe(', 'static bool fringe_write_overlap(',
                 'static std::uint32_t fringe_transfer_mask(', 'static bool fringe_pre_overlap(',
                 'static bool fringe_pending_clear(', 'static bool fringe_prefix_clear(', 'static const std::uint32_t *fringe_prefix_setup(',
                 'static bool fringe_proof_current(',
                 'static void revalidate_batch_fringe(', 'void queue_pre(', 'static void append_fringe_neighbour(',
                 'static void fringe_before_neighbour_clut('))
    (tmp_path / 'source_over_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"WG({(G / "hwdraw.wgsl").read_text()})WG";\n'
        f'const char kFixtureGsShader[] = R"WG({(G / "gs.wgsl").read_text()})WG";\n'
        'namespace ps2::gs { std::uint8_t g_memory[kMemorySize]{};\n' + tables
        + scope(gs, 'void swizzle_tables(') + '\n' + scope(gs, 'std::uint32_t address32(')
        + '}\nnamespace { using namespace ps2::gs; unsigned g_clut_slot = 0;\n' + setup + '\n}\n')
    exe = tmp_path / 'scene-fringe'
    subprocess.run(['g++', '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all', '-Wno-subobject-linkage',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
                    *['-I'+str(d) for d in (tmp_path,G,R/'src',R/'include',P/'native',sdk)],
                    str(P/'tests/rendering/materials/pc_scene_fringe_wgpu.cpp'), str(G/'at1_hd_textures.cpp'),
                    str(lib), '-Wl,-rpath,'+str(lib.parent), '-o', str(exe)],
                   check=True, timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(tmp_path), XDG_CACHE_HOME=str(tmp_path), MESA_SHADER_CACHE_DISABLE='true')
    subprocess.run([str(exe)], check=True, timeout=90, env=env)
