"""Use only implementation files already present in the verified link plan."""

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


def declarations(*lines):
    return 'namespace ps2::input_edge_trace {\n' + '\n'.join(lines) + '\n}'


edit('upstream/runtime/host/window.cpp', [(
'''#include "../runtime/src/at1_input_edge_trace.hpp"
''', ''''''), (
'''#include <chrono>''', '''#include <charconv>
#include <chrono>'''), (
'''namespace {

enum Button''', declarations('bool includes(std::uint64_t frame);') + '''

namespace {

enum Button'''), (
'''    if (!target) return;
    static bool attempted{}, release_pending{};''', '''    if (!target || !g_window) return;
    static bool attempted{}, release_pending{};'''), (
'''        if (marker!=target || !g_window || !g_desktop.focused() || g_menu.is_open() ||''',
'''        if (marker!=target || !g_desktop.focused() || g_menu.is_open() ||''')])


edit('upstream/runtime/runtime/src/system.cpp', [(
'''#include "at1_input_edge_trace.hpp"
''', ''''''), (
'''namespace ps2 {

Cpu g_cpu;''', '''namespace ps2::input_edge_trace {
bool includes(std::uint64_t frame) {
    static const bool enabled=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        return setting && std::string_view(setting)=="1";
    }();
    return enabled && tail_trace::includes(frame);
}
unsigned monitored_buttons(std::uint16_t buttons) {
    // Original controller bits for the D-pad and the area-map button (R2).
    return buttons & (0xf0u | (1u<<9));
}
} // namespace ps2::input_edge_trace

namespace ps2 {

Cpu g_cpu;'''), (
'''button & input_edge_trace::observed_pad_buttons''', '''input_edge_trace::monitored_buttons(button)''')])


edit('upstream/runtime/runtime/src/iop/sio2.cpp', [(
'''#include "../at1_input_edge_trace.hpp"''', '''#include "ps2/at1_tail_trace.hpp"'''), (
'''namespace ps2::iop::sio2 {

namespace {''', declarations('bool includes(std::uint64_t frame);', 'unsigned monitored_buttons(std::uint16_t buttons);') + '''

namespace ps2::iop::sio2 {

namespace {'''), (
'''p.buttons & input_edge_trace::observed_pad_buttons''', '''input_edge_trace::monitored_buttons(p.buttons)''')])


path = root / 'tests/input/test_native_input_events.py'
source = path.read_text(encoding='utf-8')
source = source.replace("                '-I'+str(ROOT/'upstream/runtime/runtime/src'),str(cpp)", "                str(cpp)")
source = source.replace("        latch=code[code.index('std::mutex g_pad_lock;'):",
                        "        tracing=code[code.index('namespace ps2::input_edge_trace {'):code.index('\\nnamespace ps2 {')]\n"
                        "        latch=code[code.index('std::mutex g_pad_lock;'):")
source = source.replace('#include "at1_input_edge_trace.hpp"\nnamespace tail_trace=ps2::tail_trace;',
                        '#include "ps2/at1_tail_trace.hpp"\n\'\'\'+tracing+\'\'\'\nnamespace tail_trace=ps2::tail_trace;')
path.write_text(source, encoding='utf-8')
