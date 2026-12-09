// Scene memory and submission diagnostics.
#include "state.hpp"

namespace ps2::renderer::gpu::hw {
namespace memlog {

#ifdef _WIN32
struct WinCounters {  // PROCESS_MEMORY_COUNTERS of psapi.h, through kernel32's K32GetProcessMemoryInfo so that nothing else has to be linked
    unsigned long cb, faults;
    std::size_t peak, working, qpp, qp, qnpp, qnp, pagefile, pagefile_peak;
};
bool win_counters(WinCounters &c) {
    using Fn = int(__stdcall *)(void *, void *, unsigned long);
    static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo")));
    c = WinCounters{};
    c.cb = sizeof c;
    return fn && fn(GetCurrentProcess(), &c, sizeof c);
}
#endif

double resident_mb() {
#if defined(_WIN32)
    WinCounters c;
    return win_counters(c) ? static_cast<double>(c.working) / (1024.0 * 1024.0) : 0.0;
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

Split split_mb() {
    Split r;
#if defined(__linux__)
    if (std::FILE *f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            long kb = 0;
            if (std::sscanf(line, "RssAnon: %ld kB", &kb) == 1) r.anon = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "RssFile: %ld kB", &kb) == 1) r.file = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "RssShmem: %ld kB", &kb) == 1) r.shmem = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "VmData: %ld kB", &kb) == 1) r.commit = static_cast<double>(kb) / 1024.0;
            else if (std::sscanf(line, "Threads: %ld", &kb) == 1) r.threads = kb;
        }
        std::fclose(f);
    }
#elif defined(_WIN32)
    if (WinCounters c; win_counters(c)) r.commit = static_cast<double>(c.pagefile) / (1024.0 * 1024.0);
#endif
    return r;
}
} // namespace memlog

void memlog_report(At1VkDevice device, At1VkSubmissionIndex submitted, std::uint64_t frame) {
    using namespace live;
    const auto completed=at1VkDeviceGetCompletedSubmissionIndex(device);
    const auto inflight=submitted-std::min(submitted,completed);
    if (submitted) {
        memlog::interval.max_inflight=std::max(memlog::interval.max_inflight,inflight);
        memlog::interval.max_passes = std::max(memlog::interval.max_passes, memlog::interval.sub_passes);
        memlog::interval.max_upload = std::max(memlog::interval.max_upload, memlog::interval.sub_upload);
        memlog::interval.sub_passes = memlog::interval.sub_upload = 0;
    }
    static std::uint64_t next = 0;
    static const auto t0 = std::chrono::steady_clock::now();
    if (frame < next) return;
    next = frame + g_memlog_every;
    const auto ull = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const auto mb = [](std::uint64_t v) { return static_cast<double>(v) / 1048576.0; };
    std::uint64_t buffer_bytes{}, image_bytes{};
    at1VkGetAllocationBytes(device, &buffer_bytes, &image_bytes);
    const memlog::Split sp = memlog::split_mb();
    At1VkResourceCounts counts{};
    at1VkGetResourceCounts(device, &counts);
    std::fprintf(stderr,
                 "[memlog] frame=%llu t=%.1f rss=%.1f vk_buf_mb=%.1f vk_image_mb=%.1f"
                 " rss_anon=%.1f rss_file=%.1f rss_shmem=%.1f commit=%.1f upload_mb=%.1f threads=%ld submits=%llu inflight=%llu max_inflight=%llu w_buf=%llu w_tex=%llu w_view=%llu w_bg=%llu w_rpipe=%llu w_cpipe=%llu w_enc=%llu w_shader=%llu w_layout=%llu w_playout=%llu",
                 ull(frame), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), memlog::resident_mb(),
                 mb(buffer_bytes), mb(image_bytes), sp.anon, sp.file, sp.shmem, sp.commit, mb(memlog::interval.upload_bytes), sp.threads, ull(submitted), ull(inflight), ull(memlog::interval.max_inflight), ull(counts.buffers), ull(counts.textures),
                 ull(counts.textureViews), ull(counts.descriptorSets), ull(counts.renderPipelines), ull(counts.computePipelines),
                 ull(counts.encoders), ull(counts.shaderModules), ull(counts.descriptorSetLayouts), ull(counts.pipelineLayouts));
    std::fprintf(stderr, " scene_retired=%zu scene_pipes=%zu scene_shadow_mb=%.1f max_passes=%llu max_upload_mb=%.1f\n",
                 LV.retired.size(), g_gpu.pipelines.size(), mb(g_scene_shadow_bytes), ull(memlog::interval.max_passes), mb(memlog::interval.max_upload));
    memlog::interval.max_passes = memlog::interval.max_upload = 0;
    memlog::interval.max_inflight = 0;
    memlog::interval.upload_bytes = 0;
}
} // namespace ps2::renderer::gpu::hw
