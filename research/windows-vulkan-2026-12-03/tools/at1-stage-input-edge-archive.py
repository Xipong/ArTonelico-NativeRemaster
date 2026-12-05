"""Keep the input diagnostics outside generated game's transitive header closure."""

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


header = root / 'upstream/runtime/runtime/src/at1_input_edge_trace.hpp'
header.write_text('''#pragma once

#include "ps2/at1_tail_trace.hpp"

namespace ps2::input_edge_trace {

inline bool includes(std::uint64_t frame) {
    static const bool enabled=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        return setting && std::string_view(setting)=="1";
    }();
    return enabled && tail_trace::includes(frame);
}

// Original controller bits for the D-pad and the area-map button (R2).
inline constexpr std::uint16_t observed_pad_buttons=0xf0u | (1u<<9);

} // namespace ps2::input_edge_trace
''', encoding='utf-8')


edit('upstream/runtime/host/window.cpp', [(
'''#include "ps2/at1_tail_trace.hpp"''',
'''#include "ps2/at1_tail_trace.hpp"
#include "../runtime/src/at1_input_edge_trace.hpp"'''), (
'''        if ((e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) && !e.key.repeat) {
            const auto marker=ps2::picture_frame();
            if (ps2::tail_trace::trace_input_edges(marker)) {''',
'''        if ((e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) && !e.key.repeat) {
            const auto marker=ps2::picture_frame();
            if (ps2::input_edge_trace::includes(marker)) {'''), (
'''void show_speed();

void poll() {''',
'''void queue_qa_map_key() {
    static const auto target=[] {
        const auto *setting=std::getenv("AT1_INPUT_MAP_KEY_FRAME_QA");
        if (!setting) return std::uint32_t{};
        const std::string_view number(setting);
        std::uint32_t frame{};
        const auto last=number.data()+number.size();
        const auto [end,error]=std::from_chars(number.data(),last,frame);
        return error==std::errc{} && end==last ? frame : 0u;
    }();
    if (!target) return;
    static bool attempted{}, release_pending{};
    if (attempted && !release_pending) return;
    const auto marker=ps2::picture_frame();
    if (!attempted && marker<target) return;
    const auto post=[&](bool down) {
        SDL_Event event{};
        event.type=down ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.windowID=SDL_GetWindowID(g_window);
        event.key.state=down ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.scancode=SDL_SCANCODE_M;
        event.key.keysym.sym=SDLK_m;
        const auto before=ps2::tail_trace::Clock::now();
        const bool queued=SDL_PushEvent(&event)==1;
        const auto after=ps2::tail_trace::Clock::now();
        if (ps2::input_edge_trace::includes(marker))
            ps2::tail_trace::event("input-qa-enqueue",marker,target,unsigned(down)*2+unsigned(queued),before,after);
        return queued;
    };
    if (!attempted) {
        attempted=true;
        if (marker!=target || !g_window || !g_desktop.focused() || g_menu.is_open() ||
            g_controls_capture>=0 || g_port_gate[0].blocked()) return;
        release_pending=post(true);
    }
    if (release_pending) release_pending=!post(false);
}

void show_speed();

void poll() {'''), (
'''    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();''',
'''    if (!g_script.empty()) play_pad_script();
    queue_qa_map_key();
    ps2::quick_watchdog();''')])


edit('upstream/runtime/runtime/src/system.cpp', [(
'''#include "ps2/at1_tail_trace.hpp"''',
'''#include "ps2/at1_tail_trace.hpp"
#include "at1_input_edge_trace.hpp"'''), (
'''if (!replay && tail_trace::trace_input_edges(g_frames) && g_input_frame.count)''',
'''if (!replay && input_edge_trace::includes(g_frames) && g_input_frame.count)'''), (
'''button & tail_trace::observed_pad_buttons''', '''button & input_edge_trace::observed_pad_buttons''')])


edit('upstream/runtime/runtime/src/iop/sio2.cpp', [(
'''#include "ps2/at1_tail_trace.hpp"''',
'''#include "../at1_input_edge_trace.hpp"'''), (
'''tail_trace::trace_input_edges(ps2::frames_run())''', '''input_edge_trace::includes(ps2::frames_run())'''), (
'''p.buttons & tail_trace::observed_pad_buttons''', '''p.buttons & input_edge_trace::observed_pad_buttons''')])


path = root / 'tests/input/test_native_input_events.py'
source = path.read_text(encoding='utf-8')
source = source.replace("'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp)", "'-I'+str(ROOT/'upstream/runtime/runtime/include'),\n                '-I'+str(ROOT/'upstream/runtime/runtime/src'),str(cpp)")
source = source.replace('#include "ps2/at1_tail_trace.hpp"\nnamespace tail_trace=ps2::tail_trace;',
                        '#include "at1_input_edge_trace.hpp"\nnamespace tail_trace=ps2::tail_trace;\nnamespace input_edge_trace=ps2::input_edge_trace;')
path.write_text(source, encoding='utf-8')


edit('tools/windows_private_launch.ps1', [(
'''            "AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA"''',
'''            "AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA","AT1_INPUT_EDGE_TRACE_QA","AT1_INPUT_MAP_KEY_FRAME_QA"''')])


edit('config/code-owners.json', [(
'''"symbols": ["Patch::screen_draw"]}],
      "consumers": [{"path": "upstream/runtime/host/window.cpp"}''',
'''"symbols": ["Patch::screen_draw"]}, {"path": "upstream/runtime/runtime/src/at1_input_edge_trace.hpp"}],
      "consumers": [{"path": "upstream/runtime/host/window.cpp"}''')])


edit('docs/input/core/native-input-events.md', [(
'''journal. Use isolated taps, with no scripted holds in the measured interval.''',
'''journal. Use isolated taps, with no competing scripted holds in the measured
interval. `AT1_INPUT_MAP_KEY_FRAME_QA=N` queues one synthetic `M` tap when the
window sees renderer source N. It requires the focused test window and normal
gameplay controls. Use the default binding `M` → R2. The optional
`input-qa-enqueue` record brackets SDL enqueue. `a` is N and `b` records
the down flag in bit 1 and enqueue success in bit 0. Keep N and its successors
inside the trace range and require both accepted keyboard edges. This route
uses the game window's SDL queue and does not inject a system-wide key.''')])
