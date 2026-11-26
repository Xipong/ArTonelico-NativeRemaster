"""Mode 36's native owner against its pinned retail author and consumers."""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / 'upstream/runtime/engine'


def external_slices(generated):
    """Keep the real state, allocation scope, HSE writer and projected fan.

    Only transport/resource services are test boundaries. Hooks observe
    completed source state or the next packet address; they do not replace
    arithmetic, branches, writes, lifetime or producer/consumer calls.
    """
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_effect_source_units import UNIT_PINS
    from instrument_authored_effect_units import SCOPES, graph_unit
    from test_effect_projected_hse import retail_trig_slices
    pins = {**UNIT_PINS,
            'unit_0003.cpp': '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
            'unit_0004.cpp': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
            'unit_0081.cpp': '06939e62b13b74bcce6742a7e70ead805a8738e79fe90ea41028d56f60b4690b',
            'unit_0015.cpp': 'dae468eb77a96afc69a7fd1f94ef6b7c83f111a2dc71bf317f309e62f72ad304',
            'unit_0020.cpp': 'ccfda284556838e315c45e310a499fe8ec5b25d62f52b606c3b323c3ad24c5b0'}

    def unit(n, spans, hooks=(), extra=''):
        name = f'unit_{n:04X}.cpp'
        raw = (Path(generated) / name).read_bytes()
        assert sha256(raw).hexdigest() == pins[name]
        text = raw.decode('ascii')
        if name in SCOPES:
            text = graph_unit(name,text)
            for author in ('wave','mode5','plain','layered','offset'):
                text=text.replace(f'ps2::at1_authored_effect_ingress::stage_{author}(c)','false')
            text=text.replace('ps2::at1_authored_effect_ingress::stage_external(c)',
                '(fixture_staged && (ps2::at1_effect_graph_cut::stage_guest(1),true))')
        blocks = ''
        for lo, hi in spans:
            a = text.index(f'\nL_{lo:08X}:\n') + 1
            b = text.index(f'\nL_{hi:08X}:\n') + 1 if hi else text.rindex('\n}\n\n}')
            blocks += text[a:b]
        labels = set(re.findall(r'^L_([0-9A-F]{8}):', blocks, re.M))
        assert not set(re.findall(r'goto L_([0-9A-F]{8})', blocks)) - labels
        entries = [(slot, pc) for slot, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', text)
                   if pc in labels]
        for pc, hook in hooks:
            label = f'L_{pc:08X}:\n'
            assert blocks.count(label) == 1
            blocks = blocks.replace(label, label + '    ' + hook + '\n')
        table = text[text.index(f'const std::uint16_t entries_{n:04X}'):text.index('\n};')+4]
        dispatch = 'dispatch_entry:' if 'goto dispatch_entry' in blocks else ''
        return (table + f'\nvoid unit_{n:04X}(Cpu&c,unsigned entry,unsigned depth){{{dispatch}switch(entry){{\n' +
                ''.join(f'case {slot}:goto L_{pc};\n' for slot, pc in entries) + extra +
                f'default:throw std::runtime_error("unexpected external unit {n:04X} entry");}}\n' +
                blocks + 'throw std::runtime_error("external fallthrough");}\n')

    # The frame builders are also original source: this detects the surprising
    # inner restore to the scene, instead of assuming it returns to scratch.
    pins['unit_008F.cpp'] = '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53'
    # Pinned separately below; no generated/retail file becomes a repository artifact.
    pieces = [
        unit(3, ((0x10df5c,0x10e02c),(0x10e490,0x10eb08), (0x10ecbc, 0x10ed3c))).replace(
            'void unit_0003(', 'void unit_0003_source(', 1),
        unit(0x81, ((0x3061c8, 0x306218), (0x306584, 0x306f94)),
             ((0x306888, 'if (pause(c,0x306888)) return;'), (0x3068b4, 'fan_packet(c);'),
              (0x306cd0, 'throw std::runtime_error("unowned 2D external branch");'))),
        unit(9, ((0x126328, 0x126f18),),
             ((0x126328, 'paint_actor(c);'),
              (0x12671c, 'if (pause(c,0x12671c)) return;'), (0x126790, 'hse_packet(c,false);'),
              (0x126abc, 'hse_packet(c,true);'))),
        unit(4, ((0x1119f0,0x111b00),),
             ((0x1119f0,'screen_consumer(c);'), (0x111ac0,'if (pause(c,0x111ac0)) return;'))),
        unit(0x1e, ((0x17995c, 0x1799b0), (0x17a990, 0x17abd8), (0x17b1dc, 0x17b6cc)),
             ((0x17b2d4, 'environment(c.r[16].w[0]+16);'),
              (0x17b43c, 'environment(ld32(c.r[16].w[0]));'),
              (0x17b454, 'events.push_back(Event::consumer);'))),
        unit(0x1f, ((0x17f084, 0x17f2a4),)),
        unit(0x20, ((0x182e10, 0x183100),),
             ((0x182e10, 'events.push_back(Event::inner_free);'),
              (0x182f64, 'environment(c.r[16].w[0]+16);'),
              (0x1830e8, 'environment(ld32(c.r[16].w[0]));')),
             'case 227:throw std::runtime_error("unowned framebuffer-copy source");\n'),
        unit(0x15, ((0x157fc8, None),)),
        unit(0x16, ((0x158000, 0x15811c), (0x15873c, 0x15884c)),
             ((0x158038, 'consumer(c);'), (0x158040,'if (pause(c,0x158040)) return;'))),
        unit(0x8f, ((0x33d6e0, 0x33d9d0),), ((0x33d8c8,'if (pause(c,0x33d8c8)) return;'),),
             'case 211:set32(c.r[2],16);c.pc=c.r[31].w[0];return;\n'
             'case 132:case 253:c.pc=c.r[31].w[0];return;\n'),
        retail_trig_slices(generated),
    ]
    return ''.join(pieces)


def prepare_external_retail(tmp_path):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_SYSTEM_MENU_GENERATED')
    if not elf or not generated:
        if os.getenv('GITHUB_ACTIONS') or os.getenv('AT1_REQUIRE_AOT'):
            pytest.fail('external recipe comparison requires pinned retail ELF/AOT')
        pytest.skip('requires private pinned retail ELF/AOT')
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_effect_source_units import authenticate_elf
    authenticate_elf(Path(elf).read_bytes())
    (tmp_path / 'effect_external_retail.inc').write_text(external_slices(generated), encoding='ascii')
    harness = (ROOT / 'tests/effect_source_trace_cpu.cpp').read_text('ascii')
    (tmp_path / 'effect_external_memory.inc').write_text(
        harness[harness.index('namespace ps2 {'):harness.index('\nnamespace gen {')], encoding='ascii')
    return elf


def test_external_recipe_retail(tmp_path):
    elf=prepare_external_retail(tmp_path)
    binary = tmp_path / 'effect-external'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX', os.getenv('CXX', 'clang++')), '-std=c++20', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I', ENGINE / 'include', '-I', ENGINE.parent / 'runtime/include', '-I', ENGINE.parent / 'host',
        '-I', tmp_path, ROOT / 'tests/effect_external_cpu.cpp', ENGINE / 'effect_projection.cpp',
        ENGINE / 'hse_geometry.cpp', ENGINE.parent/'runtime/src/at1_native_effect_assets.cpp','-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary, elf, tmp_path], check=True, timeout=60,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
    from effect_external_slices import replay_external_gs
    replay_external_gs(tmp_path)


def test_external_recipe_retail_vulkan(tmp_path):
    sdk_root=os.getenv('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        pytest.skip('requires pinned Linux WGPU SDK and Vulkan adapter')
    elf=prepare_external_retail(tmp_path)
    sdk=Path(sdk_root).resolve();library=(sdk/'lib/libwgpu_native.so').resolve(strict=True)
    binary=tmp_path/'external-vulkan'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX',os.getenv('CXX','clang++')),'-std=c++20','-O1','-UNDEBUG',
        '-ffp-contract=off','-DAT1_EXTERNAL_VULKAN','-I',ENGINE/'include',
        '-I',ENGINE.parent/'runtime/include','-I',ENGINE.parent/'host','-I',ROOT/'tests','-I',tmp_path,
        '-I',sdk/'include',ROOT/'tests/effect_external_cpu.cpp',ROOT/'tests/effect_external_wgpu.cpp',
        ENGINE.parent/'runtime/src/at1_native_effect_assets.cpp',
        *(ENGINE/name for name in ('effect_projection.cpp','effect_wave.cpp','wgpu_effect.cpp','wgpu_scene.cpp','hse_geometry.cpp')),
        f'-Wl,-rpath,{library.parent}',library,'-pthread','-o',binary,
    ],check=True,timeout=180)
    runtime=tmp_path/'runtime';runtime.mkdir(mode=0o700)
    env={**os.environ,'XDG_RUNTIME_DIR':str(runtime),'XDG_CACHE_HOME':str(tmp_path/'cache')}
    subprocess.run([binary,elf,tmp_path],check=True,timeout=60,env=env)
    from effect_external_slices import replay_external_pixels
    replay_external_pixels(tmp_path)
    subprocess.run([binary,elf,tmp_path,'render'],check=True,timeout=180,env=env)
