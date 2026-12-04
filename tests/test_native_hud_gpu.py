"""Execute the production HUD draw adapter with real GS/material consumers.

Only queue retirement and window Canvas submission are controlled boundaries.
No original game producer, raster, Vulkan presentation or visual acceptance is
claimed. The separate source/transport and shader/readback fixtures cover those
boundaries. AT1_HUD_SOURCE_ROOT allows an integration worktree to supply the
production files while this test itself remains in an isolated checkout.
"""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def scope(source, marker):
    start = source.index(marker)
    opening = source.index('{', start)
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                    lambda m: ' ' * len(m.group()), source[opening:], flags=re.S)
    depth = 0
    for index, char in enumerate(masked):
        depth += (char == '{') - (char == '}')
        if depth == 0:
            return source[start:opening + index + 1]
    raise ValueError('Unbalanced C++ scope: ' + marker)


def prepare_dependencies(source_root, tmp_path):
    """Keep adapter/material scopes identical for CPU and connected GPU gates."""
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    gs_source = (runtime / 'src/render/renderer.cpp').read_text()
    gpu_source = (gpu / 'gpu.cpp').read_text()
    hd_source = (gpu / 'at1_hd_gpu.inc').read_text()
    bindings_source = scope(gs_source, 'struct WorldMaterialBinding {') + ';\n'
    bindings_source += '\nstd::array<WorldMaterialBinding,2> g_world_material_bindings{};\n'
    bindings_source += scope(gs_source, 'at1::hud_source::TextureSource source_texture(') + '\n'
    bindings_source += scope(gs_source, 'std::array<scene_source::ImageSource,6> source_texture_mips(')
    (tmp_path / 'hud_source_materials.inc').write_text(bindings_source)
    bindings = [scope(hd_source, 'void hd_bind_sources() {'),
                scope(hd_source, 'at1::hd::Request hd_request(')]
    (tmp_path / 'hud_material_bindings.inc').write_text('\n'.join(bindings))
    # Resolve artwork through the shipping immutable image and palette binder.
    native_source = (gpu / 'native_image_ingress.inc').read_text()
    native = [next(line for line in gpu_source.splitlines() if line.startswith(prefix))
              for prefix in ('constexpr std::uint32_t kSetupWords =',
                             'constexpr std::uint32_t kMipWords =',
                             'namespace owned_image=')]
    native.extend(scope(gpu_source, marker) + ';' for marker in
                  ('struct SpriteImageMaterial {', 'struct PaletteView {'))
    native.extend(next(line for line in gpu_source.splitlines() if line.startswith(prefix))
                  for prefix in ('owned_image::Registry g_native_images;',
                                 'std::map<owned_image::Texture::Key,', 'using PaletteViewKey=',
                                 'std::map<PaletteViewKey,'))
    native.append(re.search(r'owned_image::TextureLease bind_native_image\([^;]+;', gpu_source).group())
    native.extend(scope(native_source, marker) + ';' for marker in
                  ('struct TextureSelection {', 'struct TextureSelections {'))
    native.append('TextureSelections g_texture_selections;')
    native.extend(scope(gpu_source, marker) for marker in
                  ('std::uint32_t z_max(', 'static std::uint32_t scissor_pair(',
                   'std::uint32_t mip_top_of(const std::uint32_t *mip) {',
                   'std::uint32_t make_setup(', 'std::uint32_t make_mip('))
    native.extend(scope(native_source, marker) for marker in
                  ('PaletteViewKey palette_view_key(', 'owned_image::PalettePatch palette_patch(',
                   'std::shared_ptr<const owned_image::Palette> native_palette_view(',
                   'owned_image::TextureLease bind_native_image('))
    (tmp_path / 'hud_native_materials.inc').write_text('\n'.join(native))
    # Keep the literal production entry gate, including ordering relative to
    # native_ui_bridge. The unrelated game-buffer raster tail is out of scope.
    admission = scope(gpu_source, 'bool draw_native_ui(const State &state,')
    admission = admission[:admission.index('    std::vector<std::uint32_t> glyph_words;')]
    admission = admission.replace('bool draw_native_ui(', 'bool fixture_native_ui(', 1)
    (tmp_path / 'hud_caption_admission.inc').write_text(
        admission + '    ++boundary::source_captions;\n    return true;\n}\n')
    return runtime, gpu


def test_production_hud_admission_and_materials(tmp_path):
    source_root = Path(os.environ.get('AT1_HUD_SOURCE_ROOT', ROOT))
    runtime, gpu = prepare_dependencies(source_root, tmp_path)
    binary = tmp_path / 'native-hud-gpu'
    flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
             '-Wno-unused-function', '-pthread', '-ffp-contract=off',
             '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    includes = [tmp_path, gpu, source_root / 'native', runtime / 'include', runtime / 'src']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
               *('-I' + str(path) for path in includes),
               str(ROOT / 'tests/native_hud_gpu_cpu.cpp'), str(gpu / 'at1_hd_textures.cpp'),
               '-o', str(binary)]
    compiled = subprocess.run(command, text=True, capture_output=True, timeout=180)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    result = subprocess.run([str(binary)], env=env, text=True, capture_output=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_HUD_GPU PASS' in result.stdout
    print(result.stdout.strip())
    print('production_hud_sha256=' + hashlib.sha256((gpu / 'at1_hud_gpu.inc').read_bytes()).hexdigest())
    if retail_rpk := os.environ.get('AT1_BATTLE_RPK'):
        elf = Path(os.environ.get('AT1_ELF', source_root / 'game-data/boot.elf'))
        loose = tmp_path / 'loose-battle'
        exported = subprocess.run([sys.executable, str(source_root/'tools/export_loose_resources.py'),
            '--elf', str(elf), '--rpk', retail_rpk, '--output', str(loose)],
            text=True, capture_output=True, timeout=60)
        assert exported.returncode == 0, exported.stdout + exported.stderr
        retail = subprocess.run([str(binary),'retail-battle-formats',str(loose)], env=env,
                                text=True, capture_output=True, timeout=90)
        assert retail.returncode == 0, retail.stdout + retail.stderr
        assert 'NATIVE_HUD_RETAIL_BATTLE PASS' in retail.stdout
        print(retail.stdout.strip())
