from pathlib import Path
import re
import sys


root = Path(sys.argv[1])


def patch(path, edits):
    file = root / path
    content = file.read_text(encoding="utf-8")
    for old, new in edits:
        content, count = re.subn(old, lambda _: new, content, flags=re.MULTILINE)
        if count != 1:
            raise ValueError(f"{path}: {count} matches for {old!r}")
    file.write_text(content, encoding="utf-8", newline="\n")


gpu = "upstream/runtime/runtime/src/render/gpu/gpu.cpp"
patch(gpu, [
    (r"^bool g_timestamps = false;\n", ""),
    (r"^At1HalQuerySet g_queries = nullptr;\nAt1HalBuffer g_query_read = nullptr;\nbool g_query_pending = false, g_query_ready = false;\nstd::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;\n", ""),
    (r"    bool measure = false, writes = false;", "    bool writes = false;"),
    (r"^void query_mapped\(At1HalMapAsyncStatus status, At1HalStringView, void \*\) \{\n[\s\S]*?^\}\n\n", ""),
    (r"^    if \(j\.measure\) \{\n[\s\S]*?^    \}\n", ""),
    (r"        j\.measure = j\.writes = false;", "        j.writes = false;"),
    (r"^    if \(g_query_ready\) \{\n[\s\S]*?^    \}\n    const bool measure=g_timestamps && !g_query_pending && card_work;\n", ""),
    (r"^    if\(card_work\)\+\+g_total_passes;\n", ""),
    (r"^    if\(measure\)at1HalEncoderWriteTimestamp\(enc,g_queries,0\);\n", ""),
    (r"^    if\(measure\) \{\n        at1HalEncoderWriteTimestamp[\s\S]*?^    \}\n", ""),
    (r"^        j\.measure = measure;\n", ""),
    (r"^        if \(measure\) g_query_pending = true;\n", ""),
    (r"^    if \(measure\) \{\n        wt::Scope s\(wt::kCopy\);\n        g_query_pending = true;[\s\S]*?^    \}\n", ""),
    (r"    At1HalFeatureName features\[4\];\n    g_timestamps = [\s\S]*?^    \}\n", "    At1HalFeatureName features[2];\n"),
    (r"^    if \(g_timestamps\) \{\n        At1HalQuerySetDescriptor [\s\S]*?^    \}\n", ""),
    (r"^double busy_ms\(\) \{\n[\s\S]*?^\}\n\n", ""),
])
patch("upstream/runtime/runtime/src/render/gpu/gpu.hpp", [(r"^double busy_ms\(\);\n", "")])
patch("upstream/runtime/runtime/src/render/renderer.hpp", [(r"^double gpu_busy_ms\(\);\n", "")])
patch("upstream/runtime/runtime/include/ps2/system.hpp", [(r"^double gpu_busy_ms\(\);\n", "")])
patch("upstream/runtime/runtime/src/render/renderer.cpp",
      [(r"^double gpu_busy_ms\(\) \{\n    return gpu::busy_ms\(\);\n\}\n\n", "")])
patch("upstream/runtime/runtime/src/system.cpp",
      [(r"^double gpu_busy_ms\(\) \{ return renderer::gpu_busy_ms\(\); \}\n", "")])
patch("upstream/runtime/host/window.cpp", [
    (r"static double cpu_start = 0\.0, gpu_start = 0\.0;", "static double cpu_start = 0.0;"),
    (r"^        gpu_start = ps2::gpu_busy_ms\(\);\n", ""),
    (r"const double cpu = process_cpu_seconds\(\), gpu = ps2::gpu_busy_ms\(\);", "const double cpu = process_cpu_seconds();"),
    (r"^    // gpu_busy_ms is the renderer's sampled GPU-time estimate, not utilization\.\n", ""),
    (r" \| GPU-time est %\.1f ms/s", ""),
    (r"std::max\(0\.0,gpu-gpu_start\)/seconds,", ""),
    (r"^    gpu_start = gpu;\n", ""),
])
patch("tests/host_presentation_win32.cpp", [
    (r"^double gpu_busy_ms\(\)\{return 0;\}\n", ""),
    (r'title\.find\("GPU-time est "\)!=std::string::npos,"actual_window_title_separates_ee_present_gpu_time"',
     'title.find(" CPU ")!=std::string::npos,"window_title_reports_simulation_presents_and_cpu"'),
])
patch("tests/rendering/presentation/test_gpu_present_ack.py", [
    (r"const bool measure = false, post_writes = post::mode\(\) == 1;", "const bool post_writes = post::mode() == 1;"),
])
patch("docs/rendering/presentation/presentation-timing.md", [
    (r'(?=^4\. Для физического вывода)',
     '   Для измерения GPU используйте отдельный запуск с `--pipeline-timing gpu`. HAL связывает отметки с индексами отправок и читает результаты после завершения прогона. Заголовок игрового окна показывает EE и Present, время CPU, память и очередь аудио.\n\n'),
])
