"""Fixed original command-label origin; optional pinned ELF audit, no assets."""
from pathlib import Path
import hashlib,os,struct,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]
def test_battle_command_anchor():
    if os.environ.get('AT1_ELF'):
        b=Path(os.environ['AT1_ELF']).read_bytes()
        assert hashlib.sha256(b).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
        for i in range(10):
            assert struct.unpack_from('<10h',b,0x49de30+20*i-0xff000)==(790,0,23*i,90,23*i+22,91,23,0,0,0)
        assert struct.unpack_from('<I4h',b,0x4a39a8-0xff000)==(0x49de30,24,1,0,0)
    with tempfile.TemporaryDirectory() as d:
        p=Path(d);source=(ROOT/'native/at1_battle_commands.hpp').read_text()
        needle='const int ox=margin;'
        assert source.count(needle)==1
        reference=source.replace('namespace at1::battle_commands {','namespace at1::battle_commands_centered_reference {').replace(needle,'const int ox=(cw-w)/2;')
        (p/'centered_reference.hpp').write_text(reference)
        exe=p/'test'
        subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(p),str(ROOT/'tests/battle_command_anchor_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
if __name__=='__main__':test_battle_command_anchor()

