"""Production command bearings and palette with synthetic glyphs and optional private assets."""
from pathlib import Path
import hashlib,os,struct,subprocess,tempfile,zlib
ROOT=Path(__file__).resolve().parents[1]
def test_battle_command_baseline():
    with tempfile.TemporaryDirectory() as d:
        exe=Path(d)/'baseline'
        subprocess.run(['g++','-std=c++20','-mavx2','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-ffunction-sections','-fdata-sections','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/battle_command_baseline_cpu.cpp'),'-Wl,--gc-sections','-o',str(exe)],check=True)
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',PS2_AT1_NATIVE_BATTLE_COMMANDS='1',PS2_AT1_NATIVE_BATTLE_NAMES='0')
        subprocess.run([str(exe)],check=True,env=env)
        if os.environ.get('AT1_ELF') and os.environ.get('AT1_LABELS'):
            elf=Path(os.environ['AT1_ELF']);catalog=Path(os.environ['AT1_LABELS'])
            with elf.open('rb') as f:b=f.read(9974325)
            assert len(b)==9974324 and hashlib.sha256(b).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
            with catalog.open('rb') as f:b=f.read((16<<20)+1)
            assert 116<len(b)<=16<<20 and b[:8]==b'AT1LBL2\0'
            assert zlib.crc32(b[:-4])==struct.unpack_from('<I',b,len(b)-4)[0]
            subprocess.run([str(exe),str(elf),str(catalog)],check=True,env=env)
if __name__=='__main__':test_battle_command_baseline()
