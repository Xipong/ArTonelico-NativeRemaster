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
    gs=(runtime/'src/gs/gs.cpp').read_text()
    call='native_pointer_submitted(frame, pointer_viewport_matches);'
    assert gs.index('wide.finish_frame(frame)') < gs.index(call) < gs.index('queue::post(queue::kPresent')
    # Selected-frame screenshots use the single-thread GPU present. If it never
    # seals a source frame, the movie flag can disable UI composition forever.
    assert 'bool present() { stamp_direct_present(); return present(display_regs()); }' in gs
    direct = gs.split('static void stamp_direct_present() {', 1)[1].split('\n}', 1)[0]
    assert 'submit_source_aspect(frame)' in direct and 'g_present_aspect =' in direct
    assert 'queue::post' not in direct
    assert 'g_options.widescreen, wide.enabled(), queued_aspect)' in gs
    system=(runtime/'src/system.cpp').read_text()
    assert 'pointer.on_frame_submitted({g_ram, kRamSize}, frame, viewport_matches);' in system
    coordinator=(ROOT/'native/at1_desktop_pointer.cpp').read_text()
    assert 's.viewport_matches=viewport_matches;' in coordinator
    assert 'presented_valid_=s.viewport_matches && geometry;' in coordinator
    # Classic and wide use the same renderer proof. A source ACK alone may
    # renew keyboard navigation but cannot admit an unrecorded pointer group.
    assert '(!environment_.wide_layout() || geometry)' not in coordinator
    print('PASS: 20 aspect/request combinations plus GS submission wiring')

if __name__=='__main__':main()
