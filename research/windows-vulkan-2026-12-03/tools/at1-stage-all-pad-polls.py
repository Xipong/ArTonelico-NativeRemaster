"""Add every valid SIO2 0x42 response to the already bounded input trace."""

from pathlib import Path
import sys


root = Path(sys.argv[1])


def edit(relative, changes):
    path = root / relative
    source = path.read_text(encoding='utf-8')
    for before, after in changes:
        if source.count(before) != 1:
            raise ValueError(f'Expected one anchor in {relative}: {before!r}')
        source = source.replace(before, after)
    path.write_text(source, encoding='utf-8')


edit('upstream/runtime/runtime/src/system.cpp', [(
'''namespace ps2::input_edge_trace {
bool includes(std::uint64_t frame) {
    static const bool enabled=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        return setting && std::string_view(setting)=="1";
    }();
    return enabled && tail_trace::includes(frame);
}''',
'''namespace ps2::input_edge_trace {
namespace {
unsigned mode() {
    static const auto selected=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        const std::string_view value=setting ? setting : "";
        if (value=="2") return 2u;
        return value=="1" ? 1u : 0u;
    }();
    return selected;
}
}
bool includes(std::uint64_t frame) { return mode() && tail_trace::includes(frame); }
bool all_polls() { return mode()==2; }''')])


edit('upstream/runtime/runtime/src/iop/sio2.cpp', [(
'''bool includes(std::uint64_t frame);
unsigned monitored_buttons''', '''bool includes(std::uint64_t frame);
bool all_polls();
unsigned monitored_buttons'''), (
'''            const unsigned current=input_edge_trace::monitored_buttons(p.buttons);
            if (current!=previous) {
                const auto now=tail_trace::Clock::now();
                tail_trace::event("input-sio2-response",ps2::frames_run(),current,p.buttons,now,now);
                previous=current;
            }''',
'''            const unsigned current=input_edge_trace::monitored_buttons(p.buttons);
            const bool changed=current!=previous, all=input_edge_trace::all_polls();
            if (changed || all) {
                const auto now=tail_trace::Clock::now();
                const auto frame=ps2::frames_run();
                if (all) tail_trace::event("input-sio2-poll",frame,current,p.buttons,now,now);
                if (changed) tail_trace::event("input-sio2-response",frame,current,p.buttons,now,now);
                previous=current;
            }''')])


edit('docs/input/core/native-input-events.md', [(
'''| `input-sio2-response` | first port 0 poll returning a changed D-pad/R2 mask | monitored button mask | full returned buttons |''',
'''| `input-sio2-response` | first port 0 poll returning a changed D-pad/R2 mask | monitored button mask | full returned buttons |
| `input-sio2-poll` | every valid port 0 `0x42` response, with `AT1_INPUT_EDGE_TRACE_QA=2` | monitored button mask | full returned buttons |''')])


edit('tests/input/test_native_input_events.py', [(
"""    def test_actual_replay_frame_adapter(self):""",
"""    def test_all_poll_trace_keeps_unchanged_controller_responses(self):
        system=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        sio2=(ROOT/'upstream/runtime/runtime/src/iop/sio2.cpp').read_text()
        tracing=system[system.index('namespace ps2::input_edge_trace {'):system.index('\\nnamespace ps2 {')]
        pad=sio2[sio2.index('constexpr std::uint8_t kDigital'):sio2.index('struct Dma {')]
        controller=sio2[sio2.index('void controller('):sio2.index('std::uint8_t xor_of(')]
        source='''
#include "ps2/at1_tail_trace.hpp"
#include <cassert>
#include <deque>
#include <vector>
'''+tracing+'''
std::uint64_t frame=25;
namespace ps2 { std::uint64_t frames_run(){return frame;} }
namespace tail_trace=ps2::tail_trace;
namespace input_edge_trace=ps2::input_edge_trace;
'''+pad+'''
Pad g_pads[2];
Feel g_feel[2];
std::deque<std::uint8_t> g_in,g_out;
bool pad_log(){return false;}
void no_device(){assert(false);}
void log_pad_command(int,std::uint8_t,const std::vector<std::uint8_t>&,const Pad&){}
'''+controller+'''
int main(){
 tail_trace::DeferEvents trace;
 g_pads[0].connected=g_pads[1].connected=true;
 g_out.resize(9);
 g_in={0x01,0x42};
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xff);
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xff);
 g_pads[0].buttons=0x0200;
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xfd);
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xfd);
 controller(0,0,4); // no complete button response
 g_pads[0].config=true;controller(0,0,9);g_pads[0].config=false;
 controller(1,0,9);
 g_in={0x01,0x41};controller(0,0,9);
 ++frame;g_in={0x01,0x42};controller(0,0,9);
}
'''
        response=[('input-sio2-response','0'),('input-sio2-response','512')]
        all_polls=[('input-sio2-poll','0'),response[0],('input-sio2-poll','0'),
                   ('input-sio2-poll','512'),response[1],('input-sio2-poll','512')]
        for mode,expected in [('0',[]),('1',response),('2',all_polls)]:
            with self.subTest(mode=mode):
                trace=self.compile_run(source,{'AT1_INPUT_EDGE_TRACE_QA':mode,'AT1_RENDER_TAIL_TRACE':'25:25'})
                fields=[line.split()[1:5] for line in trace.splitlines()]
                self.assertEqual(fields,[[f'kind={kind}','frame=25',f'a={buttons}',f'b={buttons}']
                                         for kind,buttons in expected])

    def test_actual_replay_frame_adapter(self):""")])
