"""CPU-only EE exclusive load accounting; no game, GPU, input or live timing score."""
import hashlib,json,os,subprocess
from pathlib import Path
import pytest
W=Path('/home/xipong/agent-work-main');P=Path(__file__).resolve().parents[1];R=W/'builds/ArTonelicoNative/private/runtime-desktop-v2'
def win(path):return subprocess.check_output(['wslpath','-w',str(path)],text=True).strip()
def run(command,**kwargs):
    p=subprocess.run(list(map(str,command)),capture_output=True,text=True,timeout=120,**kwargs)
    assert p.returncode==0,p.stdout+p.stderr
    return p
@pytest.mark.parametrize('platform',['linux','windows'])
def test_exclusive_active_and_disabled_modes(platform):
    obj=Path(os.environ['AGENT_OBJ_DIR'])/platform;obj.mkdir(exist_ok=True)
    out=Path(os.environ['AGENT_OUT_DIR']);source=P/'tests/native_ee_load_cpu.cpp';header=R/'runtime/src/load_stats.hpp'
    before={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in (source,header)}
    if platform=='linux':
        exe=obj/'ee-load';run(['clang++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-I',header.parent,source,'-o',exe])
    else:
        exe=obj/'ee-load.exe'
        run([W/'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe','-std=c++20','-O2','-static','-Wall','-Wextra','-Werror','-I'+win(header.parent),win(source),'-o',win(exe)])
        exe.chmod(0o755)
    cases=[]
    for enabled in (False,True):
        env={k:v for k,v in os.environ.items() if k!='PS2_IOP_LOAD'}
        if platform=='linux':
            if enabled:env['PS2_IOP_LOAD']='1'
            p=run([exe],env=env)
        else:
            code='import os,subprocess,sys; e=dict(os.environ); e.pop("PS2_IOP_LOAD",None); e.update({"PS2_IOP_LOAD":"1"} if sys.argv[2]=="1" else {}); q=subprocess.run([sys.argv[1]],env=e,capture_output=True,text=True,creationflags=0x08000000); print(q.stdout,end=""); print(q.stderr,end="",file=sys.stderr); sys.exit(q.returncode)'
            p=run(['/mnt/c/Users/Cosmi/AppData/Local/Programs/Python/Python313/python.exe','-B','-c',code,win(exe),'1' if enabled else '0'],env=env)
        result=json.loads(p.stdout);assert result['status']=='passed' and result['enabled'] is enabled;cases.append(result)
    assert all(hashlib.sha256(Path(k).read_bytes()).hexdigest()==v for k,v in before.items())
    (out/(platform+'-ee-load.json')).write_text(json.dumps({'status':'passed','scope':'CPU-only meter and actual RAII on/off; not gameplay profiling','platform':platform,'cases':cases,'sources':before},indent=2)+'\n')
