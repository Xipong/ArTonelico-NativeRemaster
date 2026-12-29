"""Add mixer-boundary availability observation to a disposable build tree."""
from pathlib import Path

SOURCE_AUDIO = Path('upstream/runtime/runtime/src/iop/at1_mono_audio.cpp')
WINDOW = Path('upstream/runtime/host/window/presentation.cpp')
SOURCE_AUDIO_HEADER = Path('upstream/runtime/host/retail_workload_source_audio.hpp')


def render(source):
    # A replay wait can complete only if both initial fetch and chunk release
    # schedule a producer. Two calls in the same path are not equivalent.
    refill = 'music_loader.set(index, slot.stream);'
    fetch, _, mix = source.partition('void fetch_music(')[2].partition('bool mix_music(')
    music_body = mix.partition('bool mix(')[0]
    released = music_body.partition('chunk.ready.store(false, std::memory_order_release);')[2]
    if source.count(refill) != 2 or refill not in fetch or refill not in released:
        raise ValueError('native ADX observer expected initial music fetch and released-chunk refill')

    def replace(line, updated):
        nonlocal source
        anchor = '\n' + line + '\n'
        if source.count(line) != 1 or anchor not in source:
            raise ValueError(f'native ADX observer anchor changed: {line!r}')
        source = source.replace(anchor, '\n' + updated + '\n')

    # Immediate and worker voice decodes both publish through Load::read.
    for flag, indent in (('chunk.ready', 12), ('ready', 8)):
        publication = ' ' * indent + flag + '.store(true, std::memory_order_release);'
        replace(publication, publication + '\n' + ' ' * indent + flag + '.notify_all();')

    begin = '    bool produced = mix_music(bus, frames);'
    replace(begin, '    native_adx_clock.begin(game_tick, static_cast<unsigned>(frames));\n' + begin)
    replace('            if (!chunk.ready.load(std::memory_order_acquire)) break;', """\
            if (!native_adx_clock.available('M', index, 0, slot.member, slot.played,
                chunk.ready.load(std::memory_order_acquire), [&] { return wait_for_audio(chunk.ready); })) break;""")
    replace('        if (slot.phase == Phase::queued) ready(slot);', """\
        if (slot.phase == Phase::queued) {
            const bool actual = slot.clip || (slot.request && slot.request->ready.load(std::memory_order_acquire));
            if (native_adx_clock.available('V', static_cast<unsigned>(&slot - slots.data()),
                slot.bank, slot.member, slot.output_frame, actual,
                [&] { return slot.request && wait_for_audio(slot.request->ready); })) ready(slot);
        }""")
    return """\
#include "../../../host/retail_workload_source_audio.hpp"
#include <atomic>
namespace {
at1::workload_clock::SourceAudioClock native_adx_clock;
bool wait_for_audio(std::atomic<bool> &ready) {
    ready.wait(false, std::memory_order_acquire);
    return ready.load(std::memory_order_acquire);
}
}
void at1::workload_clock::finish_native_adx_clock() { native_adx_clock.finish(); }
""" + source


def install(root):
    source, window = root / SOURCE_AUDIO, root / WINDOW
    instrumented = render(source.read_text())
    # Threaded shutdown uses _Exit. Flush once the final audio block is drained.
    text = window.read_text()
    # TurboKurwaTwinEngine invokes this callback immediately after draining SDL audio.
    boundary = '        settings.after_audio = []([[maybe_unused]] int status) {\n'
    if text.count(boundary) != 1 or '#include "window/run.inl"' not in text.partition(boundary)[2]:
        raise ValueError('Native PLAYER shutdown anchor changed')
    text = text.replace(boundary, boundary + '            ::at1::workload_clock::finish_native_adx_clock();\n')
    clock = Path(__file__).with_name('source_audio_clock.hpp').read_bytes()
    with (root / SOURCE_AUDIO_HEADER).open('xb') as target:
        target.write(clock)
    source.write_text(instrumented)
    window.write_text('#include "../retail_workload_source_audio.hpp"\n' + text)
