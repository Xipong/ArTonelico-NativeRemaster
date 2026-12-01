"""Bounded opt-in diagnostics: production parser/budget, no render mutation."""
from pathlib import Path
import os, subprocess

def test_production_rt_trace_budget(tmp_path):
    root=Path(__file__).resolve().parents[3]
    gpu=(root/'upstream/runtime/runtime/src/render/gpu/gpu.cpp').read_text()
    start=gpu.index('namespace rt_trace {')
    end=gpu.index('// end rt_trace',start)
    src=tmp_path/'test.cpp'
    src.write_text('#include <cstdint>\n#include <cassert>\n#include <initializer_list>\n'+gpu[start:end]+r'''
int main() {
 for(const char *s:{"", "0,1", "2,1", "1,601", "1", "1,2x", "-1,2", "1,-2", "18446744073709551616,2"}) assert(!rt_trace::Window(s).enabled);
 rt_trace::Window off(nullptr); assert(!off.scan(1));
 rt_trace::Window w("10,609"); assert(w.enabled);
 assert(!w.scan(9)&&!w.scan(610)&&w.scans==0);
 for(int i=0;i<4096;++i) assert(w.scan(10)); assert(!w.scan(10));
 rt_trace::Window cap("10,10");
 for(int i=0;i<32;++i) { assert(cap.scan(10)); ++cap.reports; }
 assert(!cap.scan(10));
}''')
    binary=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',str(src),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
