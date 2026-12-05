from pathlib import Path
import sys


root = Path(sys.argv[1])


def replace(path: str, old: str, new: str) -> None:
    file = root / path
    content = file.read_text(encoding="utf-8")
    if content.count(old) != 1:
        raise ValueError(f"{path} does not contain one copy of {old!r}")
    file.write_text(content.replace(old, new), encoding="utf-8", newline="\n")


replace("upstream/runtime/runtime/src/render/gpu/gpu.cpp",
        """    g_timestamps = at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQuery) &&
        at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQueryInsideEncoders);""",
        """    const auto *disable_title_gpu_timing = std::getenv("AT1_VULKAN_DISABLE_TITLE_TIMING_QA");
    const bool title_gpu_timing = !(info.backendType == At1HalBackendType_Vulkan &&
        disable_title_gpu_timing && std::strcmp(disable_title_gpu_timing, "1") == 0);
    if (!title_gpu_timing)
        std::fputs("[gpu] qualification: window GPU time readback disabled\\n", stderr);
    g_timestamps = title_gpu_timing && at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQuery) &&
        at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQueryInsideEncoders);""")
replace("tools/windows_private_launch.ps1",
        '            "AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"',
        '            "AT1_VULKAN_DISABLE_TITLE_TIMING_QA",\n'
        '            "AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"')
