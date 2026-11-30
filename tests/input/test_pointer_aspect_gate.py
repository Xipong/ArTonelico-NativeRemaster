"""Queued aspect admission: tiny header test, not a game/renderer build."""
import os
from pathlib import Path
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[2]

def main():
    runtime=ROOT/'upstream/runtime/runtime'
    source=r'''
#include "ps2/native_pointer.hpp"
#include <cassert>
int main() {
 for(bool requested:{false,true}) for(bool enabled:{false,true})
  for(unsigned aspect=0;aspect<5;++aspect) {
   bool expected=(!requested&&!enabled&&aspect==0)||
                 (!requested&&enabled&&aspect==1)||
                 (requested&&enabled&&aspect==2);
   assert(ps2::native_pointer_viewport_matches(requested,enabled,aspect)==expected);
  }
}
'''.replace('#include <cassert>', '#include <cassert>\n#include <initializer_list>')
    with tempfile.TemporaryDirectory() as tmp:
        cpp=Path(tmp)/'aspect.cpp';exe=Path(tmp)/'aspect'
        cpp.write_text(source)
        subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                        '-I'+str(runtime/'include'),str(cpp),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,env=dict(os.environ,ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))
    # Coordinator integration suites separately drive actual presentation ACKs
    # and verify that a refused viewport cannot dispatch a pointer action.
    print('PASS: 20 aspect/request admission outcomes')

if __name__=='__main__':main()
