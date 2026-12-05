from pathlib import Path
import sys


root = Path(sys.argv[1])
runtime = 'upstream/runtime/'
render = runtime + 'runtime/src/render/'


def edit(relative, replacements):
    file = root / relative
    contents = file.read_text(encoding='utf-8')
    for before, after in replacements:
        if contents.count(before) != 1:
            raise RuntimeError(f'{relative}: expected one occurrence of {before!r}')
        contents = contents.replace(before, after)
    file.write_text(contents, encoding='utf-8', newline='\n')


edit(render + 'gpu/gpu.cpp', [
    ('    Key key() const { return request; }',
     '    Key key() const { return request; }\n    PresentationClock::time_point started() const { return started_at; }'),
    ('        completion=wake;\n        phase.store(acquiring,',
     '        completion=wake;\n        started_at=PresentationClock::now();\n        phase.store(acquiring,'),
    ('    Key request;\n    Result result;', '    Key request;\n    PresentationClock::time_point started_at{};\n    Result result;'),
    ('bool scheduled_picture_needs_present() {', '''PresentationClock::time_point protected_source_acquire_until() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VULKAN_SOURCE_HANDOFF_QA");
        return value && std::strcmp(value,"1")==0;
    }();
    if (!enabled || !retained_acquire.active() || !g_scheduled_window_visible ||
        g_device_lost.load(std::memory_order_acquire)) return {};
    const auto &picture=scheduled_picture();
    if (!clocked_original(picture) || !host_presentation::source_edge.eligible(picture.frame) ||
        retained_acquire.key()!=retained_acquire_key(picture,true)) return {};
    const auto now=PresentationClock::now();
    const auto due=original_surface_deadline(picture);
    // Protect the host handoff of this due picture against a long successor
    // command. An early acquire still allows rendering up to the source edge.
    // Limit this priority even if the driver or a submission credit is late.
    const auto until=std::max(due,retained_acquire.started())+std::chrono::milliseconds(1);
    return due<=now && now<until ? until : PresentationClock::time_point{};
}

bool scheduled_picture_needs_present() {'''),
])
edit(render + 'gpu/gpu.hpp', [
    ('PresentationClock::time_point scheduled_source_acquire_wake();',
     'PresentationClock::time_point scheduled_source_acquire_wake();\nPresentationClock::time_point protected_source_acquire_until();'),
])
edit(render + 'renderer.cpp', [
    ('        queue::render().flush();\n        stream.wait_for_space(queue::wait);',
     '        const hitch_history::Scope wait("world-lease-wait", "ee", frame_count(), kind, 0,\n'
     '                                        std::chrono::microseconds(250));\n'
     '        queue::render().flush();\n        stream.wait_for_space(queue::wait);'),
    ('            if (original.token) {\n                using Turn',
     '            if (!original.token && !queue::render().producer_waiting_for_space() &&\n'
     '                gpu::protected_source_acquire_until()!=host_presentation::Clock::time_point{})\n'
     '                return Rendered::source_turn;\n'
     '            if (original.token) {\n                using Turn'),
    ('        const hitch_history::Scope message(trace_message ? "render-message" : nullptr, "window", next_seal, h.type, h.arg0,',
     '        const auto trace_arg=h.type==queue::kWorldScene ? h.arg1 : h.arg0;\n'
     '        const hitch_history::Scope message(trace_message ? "render-message" : nullptr, "window", next_seal, h.type, trace_arg,'),
    ('            const bool raster=work.stamp.layout==stamp.layout;\n            if(const auto *world=',
     '            const bool raster=work.stamp.layout==stamp.layout;\n'
     '            const hitch_history::Scope item("world-draw-work", "window", tail_trace::source_frame+1,\n'
     '                                           work.group.index(),ticket.serial,std::chrono::microseconds(250));\n'
     '            if(const auto *world='),
])
edit(runtime + 'host/window.cpp', [
    ('        if (acquire>now && acquire<deadline) deadline=acquire;\n    }',
     '        if (acquire>now && acquire<deadline) deadline=acquire;\n'
     '        if (held_marker) {\n'
     '            const auto handoff=gpu::protected_source_acquire_until();\n'
     '            if (handoff>now && (deadline<=now || handoff<deadline)) deadline=handoff;\n'
     '        }\n    }'),
])
edit(render + 'authored_scene.hpp', [
    ('#pragma once\n', '#pragma once\n\n#include "ps2/at1_hitch_history.hpp"\n'),
    ('    queue::render().flush();\n    std::uint32_t value;',
     '    const hitch_history::Scope wait("effect-cutover", "ee", 0, stamp.scene, stamp.layout,\n'
     '                                    std::chrono::microseconds(250));\n'
     '    queue::render().flush();\n    std::uint32_t value;'),
])
edit('tools/windows_private_launch.ps1', [
    ('"AT1_VULKAN_EARLY_ACQUIRE_QA"\n', '"AT1_VULKAN_EARLY_ACQUIRE_QA","AT1_VULKAN_SOURCE_HANDOFF_QA"\n'),
])
edit('tests/source_turn_cpu.cpp', [
    ('bool prepare_scheduled_source_drawable(){return false;}',
     'bool prepare_scheduled_source_drawable(){return false;}\n'
     'hp::Clock::time_point handoff_until{};\n'
     'hp::Clock::time_point protected_source_acquire_until(){return handoff_until>::now ? handoff_until : hp::Clock::time_point{};}'),
    ('gpu::g_motion_shown_successor_revision=0;', 'gpu::g_motion_shown_successor_revision=0;gpu::handoff_until={};'),
    ('    if (argc>1) {\n        Fixture f;\n', '''    if (argc>1 && std::string_view(argv[1])=="handoff") {
        Fixture f(60);
        const auto due=hp::boundary.deadline();
        f.stamp_predecessor(due,16'666'666ns);
        q::ring.pending.push_front({q::kWorldScene,0});
        q::ring.message_cost=31ms;
        now=due+100us;
        gpu::canonical_worker_wait=true;
        gpu::handoff_until=due+1ms;
        assert(f.render()==Rendered::source_turn && now==due+100us && q::ring.pops==1);
        // The acquired image returns while the next source's atomic work is queued.
        now=due+350us;
        gpu::canonical_worker_wait=false;
        gpu::handoff_until={};
        service_gpu_presentation(false);
        assert(shown==Frames{10} && now==due+350us);
        assert(f.render()==Rendered::busy && now==due+350us+31ms && q::ring.pops==2);
        return 0;
    }
    if (argc>1) {
        Fixture f;
'''),
    ('int main(int argc,char **){', 'int main(int argc,char **argv){'),
])
edit('tests/test_host_presentation.py', [
    ('hp::Clock::time_point deadline{}, original_due{}, acquire_wake{};',
     'hp::Clock::time_point deadline{}, original_due{}, acquire_wake{}, protected_handoff{};'),
    ('hp::Clock::time_point scheduled_source_acquire_wake() { return acquire_wake; }',
     'hp::Clock::time_point scheduled_source_acquire_wake() { return acquire_wake; }\n'
     'hp::Clock::time_point protected_source_acquire_until() { return protected_handoff; }'),
    ('    acquire_wake={};\n    deadline=hp::Clock::now()+5500us;',
     '    acquire_wake={};\n'
     '    deadline=hp::Clock::now()-200us; protected_handoff=hp::Clock::now()+600us;\n'
     '    assert(wait_for_original_deadline(true,9) && target==100600us && waited_for_marker && passive_wait);\n'
     '    assert(!wait_for_original_deadline(false,9));\n'
     '    protected_handoff={};\n'
     '    deadline=hp::Clock::now()+5500us;'),
    ("                    subprocess.run([str(binary),'motion'],check=True,timeout=10)",
     "                    subprocess.run([str(binary),'motion'],check=True,timeout=10)\n"
     "                    subprocess.run([str(binary),'handoff'],check=True,timeout=10)"),
])
