"""Install the workload observer after checking every current source owner."""
from pathlib import Path

from gpu_overlay import GPU_OWNERS, observe_gpu

HOST = Path('upstream/runtime/host')
HEADER = HOST / 'retail_workload_clock.hpp'
AUDIO = HOST / 'window/audio.cpp'
PRESENTATION = HOST / 'window/presentation.cpp'
WINDOW_OWNERS = (AUDIO, PRESENTATION)
OWNERS = (*GPU_OWNERS, *WINDOW_OWNERS)


def observe_window(edit):
    # Observe the real limiter around the call, leaving its deadline intact.
    edit(PRESENTATION, 'pace(post);', """pace(post, [](std::uint64_t target, std::uint64_t frequency) {
            ::at1::workload_clock::LimiterWait measured_wait;
            host_window::wait_until(target, frequency);
        });""")
    edit(AUDIO, 'g_pipe->frame(started);',
         "::at1::workload_clock::audio().event('F',0,started,nullptr,"
         "[](double stamp){g_pipe->frame(stamp);});")
    edit(AUDIO, 'g_pipe->note_wait(finished - started);',
         "::at1::workload_clock::audio().event('W', 0, finished - started, nullptr, "
         "[](double duration){g_pipe->note_wait(duration);});")

    edit(AUDIO, 'g_pipe->push(samples, frames, now);',
         "::at1::workload_clock::audio().event('P',unsigned(frames),now,nullptr,"
         "[&](double stamp){g_pipe->push(samples, frames, stamp);},samples);")
    callback = 'g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);'
    edit(AUDIO, callback, """::at1::workload_clock::audio().event('C',unsigned(length),audio_seconds(),stream,[&](double stamp){
        g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, stamp, mix_beep);
    });""")
    edit(AUDIO, 'void finish_audio() {\n    stop_audio_output();', '''void finish_audio() {
    ::at1::workload_clock::audio().before_close();
    stop_audio_output();
    ::at1::workload_clock::audio().finish();''')

    # The render owner can still replay paced images after the EE exits.
    close = '    if (!write_closing_native_snapshot() && result == 0) result = 1;'
    edit(PRESENTATION, close, '    std::fprintf(stderr, "[workload-cost] limiter_cpu_ns=%llu\\n",\n'
         '                 ::at1::workload_clock::limiter_cpu_ns.load());\n' + close)
    drain = 'const bool drain_diagnostic_sources = want_native_snapshot || want_present_capture ||'
    edit(PRESENTATION, drain, drain.replace('= ', '= ::at1::workload_clock::images().active || '))


def install(tree, software):
    sources = {path: (tree / path).read_text() for path in OWNERS}

    def edit(path, before, after):
        source = sources[path]
        if source.count(before) != 1:
            raise ValueError(f'Unsupported owner {path}: expected one occurrence of {before!r}')
        sources[path] = source.replace(before, after)

    observe_gpu(edit, software)
    observe_window(edit)
    for path in WINDOW_OWNERS:
        sources[path] = '#include "../retail_workload_clock.hpp"\n' + sources[path]
    with (tree / HEADER).open('xb') as target:
        target.write(Path(__file__).with_name('clock.hpp').read_bytes())
    for path, content in sources.items():
        (tree / path).write_text(content)
