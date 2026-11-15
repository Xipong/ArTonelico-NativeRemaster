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
spec = importlib.util.spec_from_file_location('builder', P/'tools/build_launcher.py')
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime',type=Path,required=True)
    args=parser.parse_args()
    out=Path(os.environ['AGENT_OUT_DIR']); obj=Path(os.environ['AGENT_OBJ_DIR'])
    r=args.runtime.resolve(strict=True)
    files=[P/'native/at1_player_settings.hpp',r/'host/at1_player_settings.hpp',r/'host/settings.hpp',r/'host/quickmenu.cpp',r/'host/quickmenu.hpp',r/'host/window.cpp',P/'native/port_launcher.cpp',P/'tests/in_game_settings_cpu.cpp',P/'tests/test_port_launcher.py',P/'tests/test_launcher_frontend.py',Path(__file__)]
    hashes={str(p):builder.digest(p) for p in files}
    assert (P/'native/at1_player_settings.hpp').read_bytes()==(r/'host/at1_player_settings.hpp').read_bytes(), 'canonical staged owner drift'
    receipt={'scope':'CPU-only; no game, GUI, GPU or OS input','sources':hashes,'commands':[],'status':'started'}
    def run(command,env=None):
        receipt['commands'].append(command)
        result=subprocess.run(command,env=env,text=True,capture_output=True,timeout=300 if 'test_port_launcher.py' in ' '.join(command) else 150)
        if result.returncode: raise RuntimeError(result.stdout+result.stderr)
        return result.stdout
    try:
        cpu=out/'settings-cpu'
        command=['g++','-std=c++20','-Wall','-Wextra','-Werror','-I'+str(P/'native'),'-I'+str(r/'host'),str(P/'tests/in_game_settings_cpu.cpp'),str(r/'host/quickmenu.cpp'),'-o',str(cpu)]
        run(command);receipt['cpu']=run([str(cpu),str(out)])
        cxx=str(builder.DEFAULT_CXX); env=builder.windows_env(out)
        include=['-I'+builder.winpath(r/'host'),'-I'+builder.winpath(r/'runtime/include'),'-I'+builder.winpath(P/'native'),'-I'+builder.winpath(Path('/home/xipong/agent-work-main/toolchains/ps2-native-deps/windows-x64/sdl2/include/SDL2'))]
        for name in ('host/window.cpp','host/quickmenu.cpp'):
            run([cxx,'-std=c++20','-O1','-g0','-DPS2_GPU','-DSDL_MAIN_HANDLED','-Wall','-Wextra','-Werror',*include,'-c',builder.winpath(r/name),'-o',builder.winpath(obj/(Path(name).stem+'.obj'))],env)
        # Same CPU menu assertions with real private RU glyph rasterizer, no HWND.
        native=out/'settings-cpu.exe'
        run([cxx,'-std=c++20','-O1','-static','-DSETTINGS_NATIVE_FONT','-Wall','-Wextra','-Werror',*include,builder.winpath(P/'tests/in_game_settings_cpu.cpp'),builder.winpath(r/'host/quickmenu.cpp'),builder.winpath(r/'runtime/src/at1_font_raster.cpp'),'-lgdi32','-o',builder.winpath(native)],env)
        native.chmod(0o755)
        receipt['native_cpu']=run([str(native),builder.winpath(out),builder.winpath(P/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf')],env)
        # Compile ordinary launcher with the shared settings owner, no execution.
        launcher=out/'ArTonelicoLauncher.exe'
        run([cxx,*builder.FLAGS,*(builder.winpath(P/name) for name in builder.SOURCES),*builder.LIBRARIES,'-o',builder.winpath(launcher)],env)
        receipt['launcher_sha256']=builder.digest(launcher)
        receipt['launcher_pe']=builder.pe_info(launcher)
        launcher.chmod(0o755)
        run([sys.executable,'-B',str(P/'tests/test_port_launcher.py'),'--launcher',str(launcher)])
        receipt['launcher_tests']={k:v for k,v in json.loads((out/'launcher-tests.json').read_text()).items() if k in ('tests_run','failures','errors','skipped','game_launched','windows_created')}
        assert all(builder.digest(p)==hashes[str(p)] for p in files),'source drift during tests'
        receipt['status']='passed'
    except Exception as e:
        receipt['status']='failed';receipt['error']=str(e)
    (out/'in-game-settings-checks.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')
    print(json.dumps(receipt,ensure_ascii=False,indent=2))
    return 0 if receipt['status']=='passed' else 1
if __name__=='__main__':raise SystemExit(main())
