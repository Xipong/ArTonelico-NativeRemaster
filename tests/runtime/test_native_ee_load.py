"""CPU-only EE exclusive load accounting against the canonical PLAYER header.

Run through agent-storage. WINDOWS_CXX and WINDOWS_PYTHON select existing
Windows tools for the WSL interop case; no game, GPU, input or timing score.
"""
import hashlib,json,os,shlex,shutil,subprocess
from pathlib import Path
import pytest
P=Path(__file__).resolve().parents[2];R=P/'upstream/runtime/runtime'
def win(path):return subprocess.check_output(['wslpath','-w',str(path)],text=True).strip()
def run(command,**kwargs):
    p=subprocess.run(list(map(str,command)),capture_output=True,text=True,timeout=120,**kwargs)
    assert p.returncode==0,p.stdout+p.stderr
    return p
@pytest.mark.parametrize('platform',['linux','windows'])
def test_exclusive_active_and_disabled_modes(platform):
    windows_cxx=os.environ.get('WINDOWS_CXX')
    windows_python=None
    if platform=='windows' and not windows_cxx:
        pytest.skip('WINDOWS_CXX selects an existing Windows compiler and requires WSL interop')
    obj=Path(os.environ['AGENT_OBJ_DIR'])/platform;obj.mkdir(exist_ok=True)
    out=Path(os.environ['AGENT_OUT_DIR']);source=P/'tests/runtime/native_ee_load_cpu.cpp';header=R/'src/load_stats.hpp'
    before={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in (source,header)}
    base_env={k:v for k,v in os.environ.items() if k!='PS2_IOP_LOAD'}
    if platform=='linux':
        compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        assert compiler, 'a host C++20 compiler is required'
        exe=obj/'ee-load';run([*compiler,'-std=c++20','-O2','-Wall','-Wextra','-Werror','-I',header.parent,source,'-o',exe])
    else:
        windows_python=os.environ.get('WINDOWS_PYTHON') or shutil.which('python.exe')
        assert windows_python, 'WINDOWS_PYTHON or python.exe on PATH is required for Windows interop'
        base_env['TEMP']=base_env['TMP']=win(obj)
        forwarded=[part for part in base_env.get('WSLENV','').split(':')
                   if part and part.split('/')[0] not in {'TEMP','TMP'}]
        base_env['WSLENV']=':'.join([*forwarded,'TEMP','TMP'])
        exe=obj/'ee-load.exe'
        run([windows_cxx,'-std=c++20','-O2','-static','-Wall','-Wextra','-Werror','-I'+win(header.parent),win(source),'-o',win(exe)],env=base_env)
        exe.chmod(0o700)
    cases=[]
    for enabled in (False,True):
        env=base_env.copy()
        if platform=='linux':
            if enabled:env['PS2_IOP_LOAD']='1'
            p=run([exe],env=env)
        else:
            assert windows_python
            code='import os,subprocess,sys; e=dict(os.environ); e.pop("PS2_IOP_LOAD",None); e.update({"PS2_IOP_LOAD":"1"} if sys.argv[2]=="1" else {}); q=subprocess.run([sys.argv[1]],env=e,capture_output=True,text=True,creationflags=0x08000000); print(q.stdout,end=""); print(q.stderr,end="",file=sys.stderr); sys.exit(q.returncode)'
            p=run([windows_python,'-B','-c',code,win(exe),'1' if enabled else '0'],env=env)
        result=json.loads(p.stdout);assert result['status']=='passed' and result['enabled'] is enabled;cases.append(result)
    assert all(hashlib.sha256(Path(k).read_bytes()).hexdigest()==v for k,v in before.items())
    (out/(platform+'-ee-load.json')).write_text(json.dumps({'status':'passed','scope':'CPU-only meter and actual RAII on/off; not gameplay profiling','platform':platform,'cases':cases,'sources':before},indent=2)+'\n')
