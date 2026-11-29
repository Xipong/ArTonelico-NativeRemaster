"""Actual textured REGLIST versus native retirement, CPU-only full-state oracle."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_native_caption_gs_state_retirement():
    from rendering.presentation.test_gpu_present_ack import scope
    source = (RUNTIME / 'src/gs/gs.cpp').read_text()
    write = scope(source, 'void write(std::uint32_t reg,')
    # Exact register cases consumed by original REGLIST and retirement XYZ3.
    # Keep their actual write counters and setup-generation prefix as well.
    # Preserve all actual vertex/TEX0 cases and actual ignored-register default.
    nop = '    default:\n        break;\n    }\n}'
    assert nop in write[write.index('    case 0x14:'):]
    write = write[:write.index('    case 0x14:')] + nop
    body = '\n'.join(scope(source, signature) for signature in (
        'static inline void kick(', 'static inline void vertex('))
    body = scope(source, 'void load_clut(std::uint64_t tex0) {') + '\n' + body
    body += '\n' + write + '\n' + '\n'.join(scope(source, signature) for signature in (
        'bool native_sprite_ready() {', 'void retire_native_sprite(const at1::native_ui::Canvas &canvas) {',
        'void retire_native_texture(const at1::native_ui::Canvas &canvas) {'))
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    (obj / 'native_caption_retire.inc').write_text(body)
    (obj / 'native_caption_render.inc').write_text(scope(source, 'bool render_native_ui(const at1::native_ui::Canvas &canvas) {')+'\n'+scope(source, 'bool consume_native_packet(std::uint64_t token,'))
    gif = (RUNTIME / 'src/gs/gif.cpp').read_text()
    gif_body = scope(gif, 'struct Path {') + ';\n'
    gif_body += 'std::uint64_t g_tags[4][4]{},g_last_tag[4][2]{}; int g_missing[4]{};\n'
    gif_body += 'void note(int,int,unsigned,char,unsigned){throw std::runtime_error("unexpected GIF register");}\n'
    gif_body += 'struct Sink { int path=1; at1::hud_packets::Walker hud{};\n' + scope(gif, 'void tag(const Path &p, const Reg128 &q) {') + '\n'
    gif_body += scope(gif, 'void reglist(std::uint32_t reg, std::uint64_t value) {') + '\n'
    gif_body += '''static bool runs(std::uint64_t,unsigned){return false;}
void packed(unsigned,const Reg128&){throw std::runtime_error("unexpected PACKED");}
void packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("unexpected PACKED run");}
void image(const std::uint8_t*,unsigned){throw std::runtime_error("unexpected IMAGE");}
};
'''
    gif_body += '''struct NativeSink : Sink {
    const std::uint8_t *native_batch = nullptr;
    std::span<const at1::native_packets::Claim> native_claims{};
    const std::uint8_t *fade_at = nullptr;
'''
    gif_body += scope(gif, 'unsigned native_packet(const std::uint8_t *data,') + '\n};\n'
    gif_body += 'template<typename Sink>\n' + scope(gif, 'void walk(Path &p,') + '\n'
    (obj / 'native_caption_gif.inc').write_text(gif_body)
    binary = obj / 'native-caption-retire'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'), '-I' + str(obj),
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               '-I' + str(RUNTIME.parent / 'engine/include'),
               str(ROOT / 'tests/ui/native_caption_retire_cpu.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 6000
    result['source_slice_sha256'] = hashlib.sha256((body+gif_body).encode()).hexdigest()
    Path(os.environ['AGENT_OUT_DIR'], 'native-caption-retire.json').write_text(json.dumps(result) + '\n')
    assert (ROOT / 'native/at1_native_ui.hpp').is_file()
    assert not (RUNTIME / 'include/at1_native_ui.hpp').exists()
    assert not (RUNTIME / 'src/gs/gpu/at1_native_ui_bridge.hpp').exists()
    assert (ROOT / 'native/at1_native_ui_bridge.hpp').is_file()
