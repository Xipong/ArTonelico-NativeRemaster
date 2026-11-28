from pathlib import Path
import os
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[3]
RUNTIME=ROOT/'upstream/runtime/runtime'

def scope(s,signature):
    start=s.index(signature); brace=s.index('{',start);depth=1;i=brace+1
    while depth:
        depth+=(s[i]=='{')-(s[i]=='}');i+=1
    return s[start:i]

def test_scratch_revision():
    memory=(RUNTIME/'src/memory.cpp').read_text()
    body='template<typename T>\n'+scope(memory,'void write_slow(std::uint32_t a, T v) {')+'\n'
    body+=scope(memory,'void slow_st128(std::uint32_t a, const Reg128 &v) {')
    # The original fast RAM path in slow_st128 uses this diagnostics counter.
    body=body.replace('++hw::g_slow_seq;', '')
    source=(ROOT/'tests/rendering/source_memory/scratch_revision_cpu.cpp').read_text().replace('/* REAL_SLOW */',body)
    with tempfile.TemporaryDirectory() as tmp:
        tmp=Path(tmp);(tmp/'test.cpp').write_text(source)
        p=subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
            '-I'+str(RUNTIME/'include'),'-I'+str(RUNTIME/'include'),'-I'+str(RUNTIME/'include/ps2'),
            str(tmp/'test.cpp'),'-o',str(tmp/'test')],capture_output=True,text=True,timeout=90)
        assert p.returncode==0,p.stdout+p.stderr
        p=subprocess.run([str(tmp/'test')],capture_output=True,text=True,timeout=30,
                         env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        assert p.returncode==0,p.stdout+p.stderr
        print(p.stdout)
if __name__=='__main__':test_scratch_revision()
