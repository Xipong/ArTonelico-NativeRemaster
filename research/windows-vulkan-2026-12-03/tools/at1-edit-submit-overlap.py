from pathlib import Path
import sys


root = Path(sys.argv[1])


def replace(path: str, old: str, new: str) -> None:
    file = root / path
    content = file.read_text(encoding="utf-8")
    if content.count(old) != 1:
        raise ValueError(f"{path} does not contain one copy of {old!r}")
    file.write_text(content.replace(old, new), encoding="utf-8", newline="\n")


gpu = "upstream/runtime/runtime/src/render/gpu/gpu.cpp"
replace(gpu, """// A drained CPU handoff is not a completed GPU submission. The render owner
// admits live work after post::drain(), then either submits itself or hands
// that slot to the single post worker. The next owner drains before reuse.
""", """// A drained CPU handoff is not a completed GPU submission. The render owner
// admits live work before submitting or handing a slot to the single post
// worker. The next owner drains before reusing queue or CPU bookkeeping.
""")
replace(gpu, """    { // before cache/arena writes, encoder creation, or post handoff
        g_live_submissions.admit("source", trace_frame);
    }
    cache_flush_writes();""", """    static const bool encode_before_fence = [] {
        const auto *value = std::getenv("AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA");
        return value && std::strcmp(value, "1") == 0;
    }();
    const bool late_admission = encode_before_fence && !present_view && !can_post() &&
        g_scheduled_presentation && hw::scene_pending() && !motion::enabled() &&
        !g_timestamps && !g_present_capture.armed() && std::strcmp(g_shader_backend, "vulkan") == 0;
    // Queue writes only stage copies. The HAL keeps staging pages and
    // command buffer resources live until their own fence, and the next
    // submit orders these copies after all older reads.
    if (!late_admission) g_live_submissions.admit("source", trace_frame);
    cache_flush_writes();""")
replace(gpu, """        wt::Scope s(wt::kSubmit);
        require_live_device();
        g_live_submissions.submit(cmd, "source", trace_frame, g_commands.size(), motion_seal);

""", """        if (late_admission) g_live_submissions.admit("source", trace_frame);
        wt::Scope s(wt::kSubmit);
        require_live_device();
        g_live_submissions.submit(cmd, "source", trace_frame, g_commands.size(), motion_seal);

""")
replace("tools/windows_private_launch.ps1",
        '            "AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"',
        '            "AT1_GPU_SUBMISSION_DEPTH_QA","AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA",\n'
        '            "AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"')
