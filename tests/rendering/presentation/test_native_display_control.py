"""Production display control, source material inheritance and GS state restore."""
import os
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tests'))
from cpp_source import scope


def test_native_display_control_and_material_state(tmp_path):
    runtime=ROOT/'upstream/runtime/runtime'
    source=(runtime/'src/gs/gs.cpp').read_text()
    definitions=scope(source,'struct WorldMaterialBinding {')+';\n'
    definitions+='std::array<WorldMaterialBinding,2> g_world_material_bindings{};\n'
    definitions+=scope(source,'struct Transfer {')+' g_transfer;\n'
    signatures=(
        'bool valid_native_display(', 'void update_native_display_control(',
        'void apply_native_display(const ::at1::display_resources::Turn &turn)',
        'void retire_image_binding(std::uint64_t object)',
        'void load_clut(std::uint64_t tex0) {', 'void load_world_palette(',
        'void apply_world_material(const scene_source::WorldMaterial &material)',
        'void apply_world_tail(const scene_source::MaterialTail &tail)',
        'void draw_world(const scene_source::WorldDraw &draw, bool raster)',
        'DisplayRegs display_regs()', 'void write_privileged(',
        'std::uint32_t shown_lines(', 'std::uint32_t display_height(',
        'DisplayOverlay display_overlay(', 'bool display(const DisplayRegs &r,',
        'bool present(const DisplayRegs &r)',
        'void native_display_state(', 'void world_material_state(', 'void render_state(',
    )
    definitions+='\n'.join(scope(source,signature) for signature in signatures)
    write=scope(source,'void write(std::uint32_t reg,')
    # Execute the real register branch that changes image/palette ownership;
    # unrelated drawing and transfer commands are outside this CPU fixture.
    write=write[:write.index('    case 0x18:')]+ '\n    default: break;\n    }\n}\n'
    definitions+='\n'+write
    (tmp_path/'native_display_control.inc').write_text(definitions)
    binary=tmp_path/'native-display-control'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-g',
        '-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(runtime/'include'),'-I'+str(runtime/'src'),'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(tmp_path),
        str(Path(__file__).with_name('native_display_control_cpu.cpp')),'-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
