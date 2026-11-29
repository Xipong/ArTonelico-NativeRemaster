#!/usr/bin/env python3
"""Authenticated retail old/current producer -> production GIF/GS vs one native compositor.

Use under agent-storage. No game process, window, or capture required.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess
from gs_date24_native import COMPILER, POWERSHELL, WGPU, winpath
from run_pc_scene_wgpu import G, R, ROOT, painter_sources
from test_title_backdrop import menu, retail


def source(obj):
    aot = Path(os.environ.get('AT1_TITLE_AOT', ROOT.parents[1] / 'builds/ArTonelicoNative/private/generated/retail-2f0a3fe2-text-ascii'))
    elf_path = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    elf_bytes = elf_path.read_bytes()
    assert hashlib.sha256(elf_bytes).hexdigest() == menu.ELF_SHA256
    elf = retail.Source(elf_bytes)
    specs = (
        ('000D', menu.UNIT_SHA256['unit_000D.cpp'], [('00134590','001348D0'), ('00134C34','00134CD0'), ('00134D30','0013520C')],
         '00134590 001345E8 00134C34 00134D30 00134D6C 00134DE8 00135040 00135098 001350D4 001350EC 00135120 00135158 00135184 001351AC',
         'case 83u: std::abort();'),
        ('0001','06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883', [('0010694C','00106A0C')], '0010694C',''),
        ('0003','388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b', [('0010DE48','0010DED4')], '0010DE48',
         'case 175u: case 203u: case 245u: case 249u: c.pc=c.r[31].w[0]; return;'),
        ('0004','a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
         [('00111844','001119F0')], '00111844',''),
    )
    funcs = []
    for unit, digest, spans, entries, leaves in specs:
        raw = (aot / f'unit_{unit}.cpp').read_bytes()
        assert hashlib.sha256(raw).hexdigest() == digest, unit
        text = raw.decode()
        bodies = [text[text.index(f'\nL_{a}:\n'):text.index(f'\nL_{b}:\n')] for a,b in spans]
        cases = []
        for label in entries.split():
            match = re.search(rf'^    case \d+u: goto L_{label};$', text, re.M)
            assert match, label
            cases.append(match[0])
        body = f'\nrequire(false,"{unit} unexpected source fallthrough");\n'.join(bodies)
        invalid = f'throw std::runtime_error("{unit} unexpected entry " + std::to_string(entry))'
        funcs.append(f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{\n'
                     f'switch(entry) {{ {" ".join(cases)} {leaves} default: {invalid}; }}\n{body}\nrequire(false,"{unit} end of slice");\n}}')
    (obj/'retail_pair.inc').write_text('\n'.join(funcs))
    desc = []
    for row in retail.descriptors(elf)[0]:
        d = int(row['descriptor'], 16)
        for off,key in [(16,'uv0_12_4'),(32,'xy0_12_4'),(48,'uv1_12_4'),(64,'xy1_12_4')]:
            desc.extend(f'st32({d+off+i*4}, {int(v)}u);' for i,v in enumerate(row[key]))
        desc.append(f'st32({d+80},1u);')
    (obj/'retail_pair_desc.inc').write_text('\n'.join(desc))
    tpl = obj/'retail_pair_templates.bin'
    tpl.write_bytes(b''.join(elf.read(addr,16) for addr in (0x94b2e0,0x94b300,0x94b530)))
    return tpl


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--windows-dx12', action='store_true', help='run on the installed Windows DX12 adapter')
    parser.add_argument('--pc-pair-parity', action='store_true',
                        help='compare the full pair: exact PC RGBA8, packed VRAM, and CLUT')
    args = parser.parse_args()
    mode = ['--pc-pair-parity'] if args.pc_pair_parity else []
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    template = source(obj)
    engine = R.parent/'engine'
    _, bounds, shaders, _, *renderer = painter_sources(obj)
    gs = (R/'src/gs/gs.cpp').read_text()
    kick = '        if (gpu_on()) {\n            if (const auto *band = std::exchange(g_new_game_band_kick, nullptr);'
    assert gs.count(kick) == 1
    gs = gs.replace(kick,
        '        if (g_pair_fixture_kick) g_pair_fixture_kick(s, s.queue);\n' +
        kick.replace('if (gpu_on())', 'else if (gpu_on())', 1))
    owner = 'State g_state;'
    assert gs.count(owner) == 1
    gs = gs.replace(owner, owner+'\nvoid (*g_pair_fixture_kick)(const State &, const Vertex *){};')
    (obj/'gs_pair_fixture.inc').write_text(gs)
    bounds.write_text('\n'.join(line for line in bounds.read_text().splitlines() if not line.startswith('namespace ps2::gif {')))
    sources = [ROOT/'tests/new_game_pair_wgpu.cpp', bounds, shaders, *renderer, R/'src/gs/gif.cpp', G/'authored_painter.cpp',
               *(engine/n for n in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp','wgpu_effect.cpp', 'scene_renderer.cpp','hse_geometry.cpp'))]
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0')
    if args.windows_dx12:
        cxx, sdk, path = str(COMPILER), WGPU, winpath
        lib = (sdk/'lib/libwgpu_native.dll.a').resolve(strict=True)
        text = bounds.read_text()
        text = text.replace('namespace ps2::gs::queue {bool active(){return false;}}\n', '')
        text = re.sub(r'namespace ps2::gs::queue \{\nvoid Ring::publish\(\).*?\n}\n', '', text, count=1, flags=re.S)
        bounds.write_text(text.replace(' namespace hitch { double thread_cpu_ms(){return 0;} }', ''))
        sources.append(R/'src/gs/queue.cpp')
        link = ['-static-libgcc','-static-libstdc++','-luser32','-lsynchronization']
        env['TEMP'] = env['TMP'] = path(obj)
        env['WSLENV'] = ':'.join([k for k in env.get('WSLENV','').split(':') if k and k.split('/')[0] not in {'TMP','TEMP'}] + ['TMP','TEMP'])
    else:
        cxx, path = os.environ.get('CXX','clang++'), str
        sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT','/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
        lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
        link = ['-Wl,-rpath,'+str(lib.parent)]
    flags = ['-std=c++20','-DPS2_GPU','-O1','-ffp-contract=off','-ffunction-sections','-fdata-sections','-pthread',
             *['-I'+path(p) for p in (obj,R/'src/gs',R/'src',R/'include',engine/'include',ROOT/'native',sdk/'include')]]
    def compile_one(src):
        out = obj/(src.stem+'.o')
        subprocess.run([cxx,*flags,'-c',path(src),'-o',path(out)],env=env,check=True,timeout=180)
        return out
    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one,sources))
    exe = obj/('new-game-pair.exe' if args.windows_dx12 else 'new-game-pair')
    subprocess.run([cxx,*map(path,objects),path(lib),*link,'-Wl,--gc-sections','-pthread','-o',path(exe)],env=env,check=True,timeout=120)
    if args.windows_dx12:
        quote = lambda arg: "'" + arg.replace("'", "''") + "'"
        script = ("$env:PS2_GPU_BACKEND='dx12'; $env:PS2_GPU_SUBMIT_THREAD='0'; $env:PS2_TILE_THREAD='0'; "
                  "$env:PATH=" + quote(path(sdk/'lib')) + "+';'+$env:PATH; & "
                  + ' '.join(map(quote, (path(exe),path(template),*mode))) + '; exit $LASTEXITCODE')
        subprocess.run([POWERSHELL,'-NoProfile','-NonInteractive','-Command',script],env=env,check=True,timeout=120)
        if args.pc_pair_parity:
            subprocess.run([POWERSHELL,'-NoProfile','-NonInteractive','-Command',"$env:PS2_AT1_TITLE_ORIGINAL='1'; " + script],
                           env=env,check=True,timeout=120)
    else:
        env.update(PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',XDG_RUNTIME_DIR=str(obj))
        subprocess.run([exe,template,*mode],env=env,check=True,timeout=120)
        if args.pc_pair_parity:
            subprocess.run([exe,template,*mode],env=dict(env,PS2_AT1_TITLE_ORIGINAL='1'),check=True,timeout=120)


if __name__ == '__main__':
    main()
