"""Apply bounded input timing diagnostics to an isolated test checkout."""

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


edit('upstream/runtime/runtime/include/ps2/at1_tail_trace.hpp', [(
'''inline bool includes(std::uint64_t frame) { const auto &r = range(); return r.first && r.first <= frame && frame <= r.last; }''',
'''inline bool includes(std::uint64_t frame) { const auto &r = range(); return r.first && r.first <= frame && frame <= r.last; }
inline bool trace_input_edges(std::uint64_t frame) {
    static const bool enabled=[] {
        const auto *setting=std::getenv("AT1_INPUT_EDGE_TRACE_QA");
        return setting && std::string_view(setting)=="1";
    }();
    return enabled && includes(frame);
}
// Original controller bits for the D-pad and the area-map button (R2).
inline constexpr std::uint16_t observed_pad_buttons=0xf0u | (1u<<9);''')])


edit('upstream/runtime/host/window.cpp', [(
'''        (void)g_desktop.sample(ps2::frames_run());
        g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());''',
'''        (void)g_desktop.sample(ps2::frames_run());
        if ((e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) && !e.key.repeat) {
            const auto marker=ps2::picture_frame();
            if (ps2::tail_trace::trace_input_edges(marker)) {
                using Clock=ps2::tail_trace::Clock;
                const auto before=Clock::now();
                const auto ticks=SDL_GetTicks();
                const auto after=Clock::now();
                const auto key=std::uint64_t(ticks)<<32 | std::uint64_t(e.type==SDL_KEYDOWN)<<16 | unsigned(e.key.keysym.scancode);
                ps2::tail_trace::event("input-sdl-key",marker,e.key.timestamp,key,before,after);
            }
        }
        g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());''')])


edit('upstream/runtime/runtime/src/system.cpp', [(
'''        pads[0] = g_pad_in[0];
        pads[1] = g_pad_in[1];''',
'''        pads[0] = g_pad_in[0];
        pads[1] = g_pad_in[1];
        if (!replay && tail_trace::trace_input_edges(g_frames) && g_input_frame.count) {
            const auto now=tail_trace::Clock::now();
            for (std::size_t n=0;n<g_input_frame.count;++n) {
                const auto &edge=g_input_frame.events[n];
                if (edge.port || edge.source!=at1::input::Source::desktop ||
                    (edge.edge!=at1::input::Edge::press && edge.edge!=at1::input::Edge::release)) continue;
                const auto button=at1::input::source_buttons(at1::input::bit(edge.action));
                if (!(button & tail_trace::observed_pad_buttons)) continue;
                const auto detail=std::uint64_t(edge.timestamp)<<32 |
                    std::uint64_t(edge.edge==at1::input::Edge::press)<<31 |
                    std::uint64_t(unsigned(edge.action))<<16 | pads[0].buttons;
                tail_trace::event("input-ee-latch",g_frames,edge.sequence,detail,now,now);
            }
        }''')])


edit('upstream/runtime/runtime/src/iop/sio2.cpp', [(
'''#include "ps2/state.hpp"''',
'''#include "ps2/state.hpp"
#include "ps2/at1_tail_trace.hpp"'''), (
'''    case 0x42: {
        data();
        std::uint8_t small''',
'''    case 0x42: {
        data();
        if (port==0 && !p.config && out_size>=5 && tail_trace::trace_input_edges(ps2::frames_run())) {
            static unsigned previous=~0u;
            const unsigned current=p.buttons & tail_trace::observed_pad_buttons;
            if (current!=previous) {
                const auto now=tail_trace::Clock::now();
                tail_trace::event("input-sio2-response",ps2::frames_run(),current,p.buttons,now,now);
                previous=current;
            }
        }
        std::uint8_t small''')])


edit('tools/windows_private_launch.ps1', [(
'''"AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"''',
'''"AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA","AT1_INPUT_EDGE_TRACE_QA"''')])


edit('docs/input/core/native-input-events.md', [(
'''## Verify and stage a change''',
'''## Match a test key to a displayed source

In an isolated PLAYER with default keys, `AT1_INPUT_EDGE_TRACE_QA=1` and
`AT1_RENDER_TAIL_TRACE=first:last` add three records to the deferred timing
journal. Use isolated taps, with no scripted holds in the measured interval.

| Record | Evidence | `a` | `b` |
| --- | --- | --- | --- |
| `input-sdl-key` | SDL millisecond timestamp for a non-repeat key in the window controller path; `begin` and `end` bracket the nearby tick sample | `SDL_KeyboardEvent.timestamp` | high 32 bits `SDL_GetTicks()`, bit 16 down, low 16 bits scancode |
| `input-ee-latch` | digital desktop D-pad or R2 edge in the game input batch | exact input sequence | high 32 bits dispatcher ticks, bit 31 press, bits 16–30 native action, low 16 bits pad buttons |
| `input-sio2-response` | first port 0 poll returning a changed D-pad/R2 mask | monitored button mask | full returned buttons |

The host `input-sdl-key` frame is the last renderer marker. Match one key
and action by direction, edge, order and the bounded timestamps. Discard
ambiguous matches. EE latch then SIO2 poll are guest delivery evidence. The
picture posted at the same EE vblank was drawn before that latch. Use the
first later source with a verified effect, such as a changed area-map region
relative to a no-input run. Join that exact token's native Present bracket
to the unique, non-dropped Windows display event for the same process and
swapchain. An inactive private desktop can establish SDL acceptance and EE/ACK
timing. It does not establish visible display. An injected SDL event excludes
device and operating-system ingress, and ETW does not measure optical response.

## Verify and stage a change''')])
