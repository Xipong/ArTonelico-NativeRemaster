"""Fail-closed prompt admission; preserve packet fallback and pure transport tests."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


@pytest.mark.parametrize('retail', [False, True], ids=['pinned-witnesses', 'retail-elf'])
def test_native_prompt_canvas_producer(retail):
    source = os.environ.get('AT1_PROMPT_ELF') or os.environ.get('AT1_ELF')
    if retail and not source:
        pytest.skip('requires the original retail ELF (AT1_PROMPT_ELF or AT1_ELF)')
    fixture = '--pinned-witnesses'
    if retail:
        elf = Path(source)
        assert hashlib.sha256(elf.read_bytes()).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
        fixture = str(elf)
    binary = Path(os.environ['AGENT_OBJ_DIR']) / ('native-prompt-canvas-retail' if retail else 'native-prompt-canvas-witnesses')
    output = Path(os.environ['AGENT_OUT_DIR'])
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
               '-Wl,--gc-sections', '-pthread', '-I' + str(ROOT / 'native'),
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               str(ROOT / 'tests/ui/native_prompt_canvas_cpu.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    prefix = 'native-prompt-canvas-retail' if retail else 'native-prompt-canvas-witnesses'
    run = subprocess.run([str(binary), fixture, str(output / (prefix + '.bin'))],
                         text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    # Seventeen retail sources: fifteen contain confirm and cancel, two only cancel.
    # Each mapped token is exercised on keyboard/mouse, PlayStation and Xbox.
    assert result['checks'] >= 343 and result['source_device_cases'] == (15 * 2 + 2) * 3
    (output / (prefix + '.json')).write_text(json.dumps(result) + '\n')
    assert not (RUNTIME / 'src/at1_input_prompts.cpp').exists()
    assert not (RUNTIME / 'include/at1_input_prompts.hpp').exists()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_input_prompts.hpp' in (RUNTIME.parent / 'CMakeLists.txt').read_text()


def test_native_prompt_gs_state_retirement():
    from rendering.presentation.test_gpu_present_ack import scope
    source = (RUNTIME / 'src/gs/gs.cpp').read_text()
    write = scope(source, 'void write(std::uint32_t reg,')
    # Exact register cases consumed by original REGLIST and retirement XYZ3.
    # Keep their actual write counters and setup-generation prefix as well.
    write = write[:write.index('    case 0x06:')] + write[write.index('    case 0x0D:'):write.index('    case 0x14:')] + '\n    default: throw std::runtime_error("unexpected GS register");\n    }\n}'
    body = '\n'.join(scope(source, signature) for signature in (
        'static inline void kick(', 'static inline void vertex('))
    body += '\n' + write + '\n' + '\n'.join(scope(source, signature) for signature in (
        'bool native_sprite_ready() {', 'void retire_native_sprite(const at1::native_ui::Canvas &canvas) {',
        'void retire_native_texture(const at1::native_ui::Canvas &canvas) {'))
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    (obj / 'native_prompt_retire.inc').write_text(body)
    (obj / 'native_prompt_render.inc').write_text(scope(source, 'bool render_native_ui(const at1::native_ui::Canvas &canvas) {'))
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
    gif_body += 'template<typename Sink>\n' + scope(gif, 'void walk(Path &p,') + '\n'
    (obj / 'native_prompt_gif.inc').write_text(gif_body)
    binary = obj / 'native-prompt-retire'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'), '-I' + str(obj),
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               '-I' + str(RUNTIME.parent / 'engine/include'),
               str(ROOT / 'tests/ui/native_prompt_retire_cpu.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 8452
    result['source_slice_sha256'] = hashlib.sha256((body+gif_body).encode()).hexdigest()
    Path(os.environ['AGENT_OUT_DIR'], 'native-prompt-retire.json').write_text(json.dumps(result) + '\n')
