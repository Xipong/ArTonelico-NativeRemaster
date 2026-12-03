# Viola Vulkan swapchain fence profiling

These captures cover source frames 1420–1533 of the Viola replay on Windows, Ryzen 7 5700X and Radeon RX 6800 XT. The game used 2560×1440 output, 125% raster, a 60 FPS cap, interpolation off and the standard live submission depth of two. The installed PLAYER was built from `8b46941f`. The reference was built from `f1e4222a` and includes #230.

| File | Contents |
|---|---|
| [viola-vulkan-pacing-evidence.zip](viola-vulkan-pacing-evidence.zip) | Original Vulkan API QPC measurements, game-only DxgKrnl GPU packet events, linked per-frame data, engine timing logs, same-build controls, hardware tables, reproducer instructions and capture source |
| [viola-r125-renderdoc-replay-rgp.zip](viola-r125-renderdoc-replay-rgp.zip) | Native AMD Radeon GPU Profiler capture of the 125% RenderDoc replay |
| [SHA256SUMS](SHA256SUMS) | Archive checksums |

The DxgKrnl export retains the measured GPU events for the 114 matched scene submissions. The full machine-wide ETL is retained on the profiling host. The RGP capture records replay work and has its own timing basis. Application cadence was captured on an isolated desktop.
