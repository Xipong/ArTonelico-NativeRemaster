from pathlib import Path
import sys

root = Path(sys.argv[1])
file = root / 'upstream/runtime/runtime/src/render/gpu/gpu.cpp'
data = file.read_text()
before = '''    const auto wake=scheduled_source_acquire_wake();
    const auto now=PresentationClock::now();
    // The picture was sealed on the render owner and its scene submission
    // has reached the queue once the submit owner is idle.
    if (wake==PresentationClock::time_point{} || now<wake || now>=wake+source_acquire_lead || !post::try_idle())
        return false;'''
after = '''    const auto wake=scheduled_source_acquire_wake();
    if (wake==PresentationClock::time_point{}) return false;
    const auto now=PresentationClock::now();
    // The picture was sealed on the render owner and its scene submission
    // has reached the queue once the submit owner is idle.
    if (now<wake || now>=wake+source_acquire_lead || !post::try_idle()) return false;'''
assert data.count(before) == 1
file.write_text(data.replace(before, after))
file = root / 'tests/rendering/presentation/gpu_present_ack_cpu.cpp'
data = file.read_text()
before = 'bool trace_present_completion=false;'
assert data.count(before) == 1
data = data.replace(before, before + '\nbool prefetch_credit_pressure=false;')
before = '''    // The recording stand-in never emits a dependent prefix under acquire.
    // A routine completion poll is not required to make a real surface ACK.
    fake::check(!fake::outstanding_image || sync, "opportunistic poll before acquired image presented");'''
after = '''    // Ordinary successful presents do not poll while holding the image. A
    // prefetched image may need to recheck the oldest live credit without waiting.
    fake::check(!fake::outstanding_image || sync || (fake::prefetch_credit_pressure && !index),
                "opportunistic poll before acquired image presented");'''
assert data.count(before) == 1
file.write_text(data.replace(before, after))
file = root / 'tests/rendering/presentation/gpu_present_slow_fixture.hpp'
data = file.read_text()
before = '''    if (scenario=="credit") {
        g_live_submissions.submit(cmd);'''
assert data.count(before) == 1
file.write_text(data.replace(before, '''    if (scenario=="credit") {
        fake::prefetch_credit_pressure=true;
        g_live_submissions.submit(cmd);'''))
file = root / 'upstream/runtime/host/window.cpp'
data = file.read_text()
before = '''        if (g_scheduled_gpu && !g_menu_redraw && !drain_diagnostic_sources) {
            const auto acquire=ps2::renderer::gpu::scheduled_source_acquire_wake();
            const auto now=host_presentation::Clock::now();
            if (acquire>now) budget=std::clamp(std::chrono::duration<double,std::milli>(acquire-now).count(),0.25,budget);
        }'''
after = '''        if (g_scheduled_gpu && !g_menu_redraw && !drain_diagnostic_sources) {
            const auto acquire=ps2::renderer::gpu::scheduled_source_acquire_wake();
            if (acquire!=host_presentation::Clock::time_point{}) {
                const auto now=host_presentation::Clock::now();
                if (acquire>now) budget=std::clamp(std::chrono::duration<double,std::milli>(acquire-now).count(),0.25,budget);
            }
        }'''
assert data.count(before) == 1
file.write_text(data.replace(before, after))
