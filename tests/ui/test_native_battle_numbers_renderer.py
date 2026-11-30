"""Typed numeric consumer and actual GIF/GS retirement, without a game window."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RT = ROOT / 'upstream/runtime/runtime'
GPU = RT / 'src/gs/gpu'


def run_fixture(tmp_path, name, extra=()):
    binary = tmp_path / name
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               *('-I' + str(p) for p in (tmp_path, ROOT / 'native', GPU, RT / 'include', RT / 'src',
                                         RT.parent / 'engine/include')),
               str(ROOT / 'tests' / (name + '.cpp')), *map(str, extra), '-o', str(binary)]
    built = subprocess.run(command, text=True, capture_output=True, timeout=180)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=90,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    result['source_slice_sha256'] = hashlib.sha256(b''.join(p.read_bytes() for p in sorted(tmp_path.glob('*.inc')))).hexdigest()
    Path(os.environ['AGENT_OUT_DIR'], name + '.json').write_text(json.dumps(result) + '\n')
    return result


def test_typed_battle_number_consumer(tmp_path):
    from test_native_hud_gpu import prepare_dependencies, scope
    prepare_dependencies(ROOT, tmp_path)
    source = (GPU / 'gpu.cpp').read_text()
    hd = (GPU / 'at1_hd_gpu.inc').read_text()
    helpers = [scope(source, 'struct Range {') + ';', scope(source, 'void page_size('),
               scope(source, 'Range pages('), scope(hd, 'std::uint32_t hd_read_mask('),
               scope(hd, 'std::uint32_t hd_write_mask('), scope(hd, 'bool compose_battle_numbers(')]
    (tmp_path / 'number_helpers.inc').write_text('\n'.join(helpers))
    (tmp_path / 'number_consumer.inc').write_text(scope(source, 'bool draw_battle_numbers('))
    result = run_fixture(tmp_path, 'native_battle_numbers_renderer_cpu', (GPU / 'at1_hd_textures.cpp',))
    assert result['checks'] >= 100
    assert not result['game_launched']


def test_numeric_gif_retirement(tmp_path):
    from rendering.presentation.test_gpu_present_ack import scope
    source = (RT / 'src/gs/gs.cpp').read_text()
    write = scope(source, 'void write(std::uint32_t reg,')
    alpha_start = write.index('    case 0x42:')
    alpha = write[alpha_start:write.index('    case ', alpha_start + len('    case 0x42: case 0x43:'))]
    write = write[:write.index('    case 0x14:')] + alpha + '\n    default: break;\n    }\n}'
    signatures = ('void load_clut(std::uint64_t tex0) {', 'static inline void kick(',
                  'static inline void vertex(')
    bodies = scope(source, 'struct WorldMaterialBinding {') + ';\n' + \
        'std::array<WorldMaterialBinding,2> g_world_material_bindings{};\n' + \
        '\n'.join(scope(source, s) for s in signatures) + '\n' + write + '\n'
    bodies += scope(source, 'void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {')
    (tmp_path / 'number_retirement.inc').write_text(bodies)
    gif = (RT / 'src/gs/gif.cpp').read_text()
    walker = scope(gif, 'struct Path {') + ';\n'
    walker += 'std::uint64_t g_tags[4][4]{},g_last_tag[4][2]{};int g_missing[4]{};\n'
    walker += 'void note(int,int,unsigned,char,unsigned){throw std::runtime_error("unexpected GIF register");}\n'
    walker += 'struct Sink {int path=1;at1::hud_packets::Walker hud{};\n'
    walker += scope(gif, 'void tag(const Path &p, const Reg128 &q) {') + '\n'
    walker += scope(gif, 'void reglist(std::uint32_t reg, std::uint64_t value) {') + '\n'
    walker += '''static bool runs(std::uint64_t,unsigned){return false;}
void packed(unsigned reg,const Reg128&q){if(reg!=14)throw std::runtime_error("expected ALPHA A+D");gs::write(unsigned(q.d[1])&255u,q.d[0]);}
void packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("unexpected PACKED run");}
void image(const std::uint8_t*,unsigned){throw std::runtime_error("unexpected IMAGE");}
};
'''
    walker += 'template<typename Sink>\n' + scope(gif, 'void walk(Path &p,')
    (tmp_path / 'number_gif.inc').write_text(walker)
    result = run_fixture(tmp_path, 'native_battle_numbers_retire_cpu')
    assert result['cases'] == 1024 and result['checks'] >= 7000
    assert result['opaque_cases'] == 512 and result['faded_cases'] == 512
