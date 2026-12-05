"""Exercise the bounded latch diagnostic through the existing input fixture."""

from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'tests/input/test_native_input_events.py'
source = path.read_text(encoding='utf-8')


def edit(before, after, count=1):
    global source
    if source.count(before) != count:
        raise ValueError(f'Expected {count} fixture anchors: {before!r}')
    source = source.replace(before, after)


edit('def compile_run(self,source):', 'def compile_run(self, source, environment=None):')
edit("""                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})""", """                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),
                '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True,timeout=60)
            run = subprocess.run([str(exe)],capture_output=True,text=True,timeout=30,
                                 env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0',**(environment or {})})
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            return run.stderr""")
edit('#include "desktop_pointer.hpp"', '#include "desktop_pointer.hpp"\n#include "ps2/at1_tail_trace.hpp"\nnamespace tail_trace=ps2::tail_trace;', 2)
edit("""#include <cstdio>
'''+pad+'''""", """#include <cstdio>
std::uint64_t g_frames=1;
'''+pad+'''""")
anchor = "        self.compile_run('''\n#include \"at1_input_events.hpp\""
if source.count(anchor) != 2:
    raise ValueError('Expected two production latch fixtures')
source = source.replace(anchor, anchor.replace('self.compile_run', 'trace = self.compile_run'), 1)
edit(''' using namespace at1::input;
 submit_native_input({Action::confirm,Edge::press,Source::desktop});''', ''' using namespace at1::input;
 tail_trace::DeferEvents trace;
 submit_native_input({Action::right,Edge::press,Source::desktop,0,0,42});
 latch_pads_now();assert(observed[0].buttons==(1u<<5));
 submit_native_input({Action::right,Edge::release,Source::desktop,0,0,43});
 latch_pads_now();assert(!observed[0].buttons);
 submit_native_input({Action::confirm,Edge::press,Source::desktop});''')
edit(''' std::puts("actual runtime input latch PASS");
}
\'\'\')''', ''' std::puts("actual runtime input latch PASS");
}
\'\'\', {'AT1_INPUT_EDGE_TRACE_QA':'1','AT1_RENDER_TAIL_TRACE':'1:1'})
        press = (42 << 32) | (1 << 31) | (3 << 16) | (1 << 5)
        release = (43 << 32) | (3 << 16)
        rows = [line.split()[1:5] for line in trace.splitlines()]
        self.assertEqual(rows,[['kind=input-ee-latch','frame=1','a=1',f'b={press}'],
                               ['kind=input-ee-latch','frame=1','a=2',f'b={release}']])''')
path.write_text(source, encoding='utf-8')
