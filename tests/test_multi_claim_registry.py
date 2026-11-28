"""Real bounded multi-claim registry, no guest execution or GPU fixture."""
from pathlib import Path
import os
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[1]
def test_multi_claim_registry():
    assert (ROOT/'native/at1_native_packets.hpp').is_file()
    assert not (ROOT/'upstream/runtime/runtime/include/at1_native_packets.hpp').exists()
    with tempfile.TemporaryDirectory() as tmp:
        binary=Path(tmp)/'test'
        r=subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_multi_claim_registry_cpu.cpp'),'-o',str(binary)],capture_output=True,text=True)
        assert r.returncode==0,r.stdout+r.stderr
        r=subprocess.run([str(binary)],capture_output=True,text=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        assert r.returncode==0,r.stdout+r.stderr
        print(r.stdout)
if __name__=='__main__':test_multi_claim_registry()
