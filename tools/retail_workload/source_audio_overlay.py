"""Add mixer-boundary availability observation to a disposable build tree."""
from pathlib import Path

SOURCE_AUDIO = Path('upstream/runtime/runtime/src/iop/at1_mono_audio.cpp')
WINDOW = Path('upstream/runtime/host/window.cpp')
SOURCE_AUDIO_HEADER = Path('upstream/runtime/host/retail_workload_source_audio.hpp')

def render(source):
    def replace(old, new):
        nonlocal source
        if source.count(old) != 1:
            raise ValueError(f'native ADX observer anchor changed: {old!r}')
        source = source.replace(old, new)
    source = ('#include "../../../host/retail_workload_source_audio.hpp"\n'
              'namespace { at1::workload_clock::SourceAudioClock native_adx_clock; }\n'
              'void at1::workload_clock::finish_native_adx_clock() { native_adx_clock.finish(); }\n' + source)
    replace('ready.store(true, std::memory_order_release);\n    }\n};\n\nclass Loader',
            'ready.store(true, std::memory_order_release);\n        ready.notify_all();\n    }\n};\n\nclass Loader')
    replace('if (!chunk.ready.load(std::memory_order_acquire)) {', '''const auto available = native_adx_clock.available(
                'M', index, 0, slot.member, slot.played, chunk.ready.load(std::memory_order_acquire), [&] {
                    // A worker may have checked a still-full ring just before
                    // the consumer returned its slot. Requeue once after it exits.
                    for (unsigned attempt = 0; attempt < 2; ++attempt) {
                        fill_music(index);
                        slot.stream->scheduled.wait(true, std::memory_order_acquire);
                        if (chunk.ready.load(std::memory_order_acquire)) return true;
                    }
                    return false;
                });
            if (!available) {''')
    replace('bool produced = mix_music(bus, frames);', '''native_adx_clock.begin(game_tick, static_cast<unsigned>(frames));
    bool produced = mix_music(bus, frames);''')
    replace('if (slot.phase == Phase::queued) ready(slot);', '''if (slot.phase == Phase::queued && slot.request) {
            auto &flag = slot.request->ready;
            const bool visible = native_adx_clock.available('V', static_cast<unsigned>(&slot - slots.data()), slot.bank,
                slot.member, slot.output_frame, flag.load(std::memory_order_acquire), [&] {
                    flag.wait(false, std::memory_order_acquire);
                    return flag.load(std::memory_order_acquire);
                });
            if (visible) ready(slot);
        }''')
    return source

def install(root):
    source = root / SOURCE_AUDIO
    source.write_text(render(source.read_text()))
    # The threaded PLAYER intentionally uses _Exit after draining its owners.
    # The mixer has joined at this point, so its last real block is observable.
    window = root / WINDOW
    text = window.read_text()
    boundary = '    g_frame_log.finish();  // _Exit bypasses the guard in threaded player builds.'
    if text.count(boundary) != 1:
        raise ValueError('Native PLAYER shutdown anchor changed')
    text = text.replace(boundary, '    at1::workload_clock::finish_native_adx_clock();\n' + boundary)
    window.write_text('#include "retail_workload_source_audio.hpp"\n' + text)
    header = root / SOURCE_AUDIO_HEADER
    with header.open('xb') as target:
        target.write(Path(__file__).with_name('source_audio_clock.hpp').read_bytes())
