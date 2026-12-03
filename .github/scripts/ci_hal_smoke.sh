#!/usr/bin/env bash
set -euo pipefail

xvfb-run -a python tests/rendering/source_memory/run_wgpu_compute_order.py --surface-x11 --backend vulkan-cpu --work-dir "$RUNNER_TEMP/hal-compute"
python tests/rendering/hal/run_hal_pipeline.py --library "$AT1_LINUX_VULKAN_ROOT/lib/libat1_vulkan_hal.so" --work-dir "$RUNNER_TEMP/hal-pipelines"
python tests/run_native_hud_window_wgpu.py --work-dir "$RUNNER_TEMP/hal-hud"
