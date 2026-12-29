#!/usr/bin/env python3
"""CPU-only menu/store/presentation tests + Windows host object compilation.
No game, HWND, GPU, desktop switching or OS input. Use agent-storage.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys

P = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('builder', P/'tools/windows_toolchain.py')
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime',type=Path,required=True)
    args=parser.parse_args()
    out=Path(os.environ['AGENT_OUT_DIR']); obj=Path(os.environ['AGENT_OBJ_DIR'])
    r=args.runtime.resolve(strict=True)
    window_sources = [r/'host/window.cpp', *sorted((r/'core/host/window').glob('*.cpp')), *sorted((r/'host/window').glob('*.cpp'))]
    files=[r/'core/runtime/include/ps2/scripted_input.hpp',P/'native/at1_player_settings.hpp',P/'native/at1_font_raster.cpp',r/'host/settings.hpp',r/'host/quickmenu.cpp',r/'host/quickmenu.hpp',*window_sources,*sorted((r/'core/host/window').glob('*.hpp')),r/'core/host/presentation.hpp',*sorted((r/'host/window').glob('*.hpp')),P/'native/port_launcher.cpp',P/'tests/in_game_settings_cpu.cpp',Path(__file__)]
    hashes={str(p):builder.digest(p) for p in files}
    assert not (r/'host/at1_player_settings.hpp').exists(), 'retired settings copy shadows canonical owner'
    receipt={'scope':'CPU-only; no game, GUI, GPU or OS input','sources':hashes,'commands':[],'status':'started'}
    def run(command,env=None):
        receipt['commands'].append(command)
        result=subprocess.run(command,env=env,text=True,capture_output=True,timeout=300 if 'test_port_launcher.py' in ' '.join(command) else 150)
        if result.returncode: raise RuntimeError(result.stdout+result.stderr)
        return result.stdout
    try:
        cpu=out/'settings-cpu'
        command=['g++','-std=c++20','-Wall','-Wextra','-Werror','-I'+str(P/'native'),'-I'+str(r/'host'),'-I'+str(r/'core/host'),'-I'+str(r/'core/runtime/include'),str(P/'tests/in_game_settings_cpu.cpp'),str(r/'host/quickmenu.cpp'),'-o',str(cpu)]
        run(command);receipt['cpu']=run([str(cpu),str(out)])
        cxx=str(builder.require_compiler()); env=builder.windows_env(out)
        generated=obj/'generated-cursor'
        run(['cmake',f'-DAT1_CURSOR_ASSETS={P / "assets/cursors"}',
             f'-DAT1_CURSOR_HEADER={generated / "at1_cursor_art.hpp"}',
             '-P',str(r/'cmake/embed-cursors.cmake')])
        include=['-I'+builder.winpath(path) for path in
                 (generated,r/'host',r/'runtime/include',r/'engine/include',P/'native',
                  r/'core/host',r/'core/runtime/include',r/'core/engine/include',r/'core/engine/vulkan/include',
                  builder.SDK_ROOT/'ps2-native-deps/windows-x64/sdl2/include/SDL2')]

        for path in [*window_sources, r/'host/quickmenu.cpp']:
            run([cxx,'-std=c++20','-O1','-g0','-DSDL_MAIN_HANDLED','-Wall','-Wextra','-Werror',*include,'-c',builder.winpath(path),'-o',builder.winpath(obj/('-'.join(path.relative_to(r).with_suffix('').parts)+'.obj'))],env)
        # Same CPU menu assertions with real private RU glyph rasterizer, no HWND.
        native=out/'settings-cpu.exe'
        run([cxx,'-std=c++20','-O1','-static','-DSETTINGS_NATIVE_FONT','-Wall','-Wextra','-Werror',*include,builder.winpath(P/'tests/in_game_settings_cpu.cpp'),builder.winpath(r/'host/quickmenu.cpp'),builder.winpath(P/'native/at1_font_raster.cpp'),'-lgdi32','-o',builder.winpath(native)],env)
        native.chmod(0o755)
        receipt['native_cpu']=run([str(native),builder.winpath(out),builder.winpath(P/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf')],env)
        # Compile the production embedded entrypoint against the same settings
        # owner; this check has no second executable or process-spawn backend.
        startup=obj/'player-entry.obj'
        run([cxx,'-std=c++20','-O1','-DAT1_EMBEDDED_PLAYER','-Wall','-Wextra','-Werror',*include,'-I'+builder.winpath(r/'core/runtime/src/render/gpu'),
             '-c',builder.winpath(P/'native/port_launcher.cpp'),'-o',builder.winpath(startup)],env)
        receipt['player_entry_sha256']=builder.digest(startup)
        assert all(builder.digest(p)==hashes[str(p)] for p in files),'source drift during tests'
        receipt['status']='passed'
    except Exception as e:
        receipt['status']='failed';receipt['error']=str(e)
    (out/'in-game-settings-checks.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')
    print(json.dumps(receipt,ensure_ascii=False,indent=2))
    return 0 if receipt['status']=='passed' else 1
if __name__=='__main__':raise SystemExit(main())
