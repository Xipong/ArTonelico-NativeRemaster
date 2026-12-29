"""Install the workload observer after checking every current source owner."""
from pathlib import Path

from gpu_overlay import GPU_OWNERS, observe_gpu

HOST = Path('upstream/runtime/host')
HEADER = HOST / 'retail_workload_clock.hpp'
CMAKE = HOST.parent / 'CMakeLists.txt'
DESKTOP = HOST.parent / 'core/cmake/desktop.cmake'
AUDIO_SOURCE = '"${PS2_RUNTIME_ROOT}/host/window/audio.cpp"'
PRESENTATION = HOST / 'window/presentation.cpp'
OWNERS = (*GPU_OWNERS, CMAKE, PRESENTATION)


def observe_window(edit):
    # Observe the real limiter around the call, leaving its deadline intact.
    edit(PRESENTATION, 'frame.post(ps2::post_present, tracing);', """frame.post(ps2::post_present, tracing, [](std::uint64_t target, std::uint64_t frequency) {
            ::at1::workload_clock::LimiterWait measured_wait;
            host_window::wait_until(target, frequency);
        });""")
    # Instrument the actual audio owner without modifying the pinned runtime.
    window = '    ps2_add_desktop('
    edit(CMAKE, window,
         f'    set_property(SOURCE {AUDIO_SOURCE} APPEND PROPERTY COMPILE_DEFINITIONS\n'
         '        [[PS2_AUDIO_OBSERVER_HEADER="retail_workload_clock.hpp"]])\n' + window)

    # The render owner can still replay paced images after the EE exits.
    close = '    static void stop_output() {\n'
    edit(PRESENTATION, close, close + '        std::fprintf(stderr, "[workload-cost] limiter_cpu_ns=%llu\\n",\n'
         '                     ::at1::workload_clock::limiter_cpu_ns.load());\n')
    drain = 'drain_diagnostic_sources = want_native_snapshot || want_present_capture ||'
    edit(PRESENTATION, drain, drain.replace('= ', '= ::at1::workload_clock::images().active || '))


def install(tree, software):
    sources = {path: (tree / path).read_text() for path in OWNERS}

    def edit(path, before, after):
        source = sources[path]
        if source.count(before) != 1:
            raise ValueError(f'Unsupported owner {path}: expected one occurrence of {before!r}')
        sources[path] = source.replace(before, after)

    desktop = (tree / DESKTOP).read_text()
    window = desktop.partition('set(window_sources')[2].partition(')')[0]
    if window.count(AUDIO_SOURCE) != 1:
        raise ValueError(f'Unsupported owner {DESKTOP}: expected a single TurboKurwaTwinEngine audio source')

    observe_gpu(edit, software)
    observe_window(edit)
    # SDL must declare the platform intrinsics before the CPU feature macros
    # from the observer's digest implementation.
    host = '#include "window/presentation.inl"'
    edit(PRESENTATION, host, host + '\n#include "../retail_workload_clock.hpp"')
    with (tree / HEADER).open('xb') as target:
        target.write(Path(__file__).with_name('clock.hpp').read_bytes())
    for path, content in sources.items():
        (tree / path).write_text(content)
