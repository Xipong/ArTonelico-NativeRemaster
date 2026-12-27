#!/usr/bin/env bash
set -euo pipefail

# Includes the real Vulkan 1.3 shader-module and plain-swapchain regressions;
# ignored here means runtime-dependent, not optional in the GPU gate.
vulkan_tests="$AT1_LINUX_VULKAN_ROOT/bin/at1-vulkan-tests"
profiler_test=commands::packet::tests::detailed_timing_keeps_immediate_deferred_and_cancelled_lists_distinct
env -u AT1_VK_PASS_TIMING -u AT1_VK_WSI_TIMING "$vulkan_tests" --include-ignored --test-threads=1 --skip "$profiler_test"

# Keep profiling off in smoke tests; enable it only for its integration test.
# An exact filter alone succeeds with zero tests if the fixture is renamed.
"$vulkan_tests" --list --format terse --include-ignored --exact "$profiler_test" | grep -Fx "$profiler_test: test"
AT1_VK_PASS_TIMING=1 "$vulkan_tests" --include-ignored --test-threads=1 --exact "$profiler_test"

# Check the host journal against the same real WSI lifetime fixtures, both
# with presentation fences and without. Do not mix it with GPU timestamps.
for wsi_test in wsi::tests::native_wsi_acquire_present_discard_and_resize \
                wsi::tests::native_wsi_vulkan14_without_maintenance; do
    "$vulkan_tests" --list --format terse --include-ignored --exact "$wsi_test" | grep -Fx "$wsi_test: test"
    env -u AT1_VK_PASS_TIMING AT1_VK_WSI_TIMING=1 "$vulkan_tests" --include-ignored --test-threads=1 --exact "$wsi_test"
done

if xvfb-run -a python tests/rendering/source_memory/run_vulkan_compute_order.py --surface-x11 --resource-rounds 20 --backend vulkan-cpu --work-dir "$RUNNER_TEMP/vulkan-compute"; then
    :
else
    status=$?
    # A native abort otherwise leaves only SIGABRT in the Python traceback.
    # Capture a bounded backtrace from the same fixture without turning the
    # original failure into a successful retry.
    if [[ -x "$RUNNER_TEMP/vulkan-compute/vulkan-resource-order" ]] && ! command -v gdb >/dev/null; then
        timeout 120s sudo apt-get install -y --no-install-recommends gdb || {
            timeout 60s sudo apt-get update -qq &&
                timeout 120s sudo apt-get install -y --no-install-recommends gdb
        } || true
    fi
    if command -v gdb >/dev/null && [[ -x "$RUNNER_TEMP/vulkan-compute/vulkan-resource-order" ]]; then
        timeout 90s xvfb-run -a gdb --batch -ex 'set pagination off' -ex run \
            -ex 'thread apply all bt 16' --args \
            "$RUNNER_TEMP/vulkan-compute/vulkan-resource-order" vulkan-cpu surface-x11 || true
    fi
    exit "$status"
fi
python tests/rendering/vulkan/run_vulkan_pipeline.py --library "$AT1_LINUX_VULKAN_ROOT/lib/libat1_vulkan.so" --work-dir "$RUNNER_TEMP/vulkan-pipelines"
python tests/run_native_hud_window_vulkan.py --work-dir "$RUNNER_TEMP/vulkan-hud"
python tests/run_native_blit_linux.py --smoke --out "$RUNNER_TEMP/native-blit-smoke"
mkdir -p "$RUNNER_TEMP/pc-sampling"
AGENT_OBJ_DIR="$RUNNER_TEMP/pc-sampling" AGENT_OUT_DIR="$RUNNER_TEMP/pc-sampling" \
    python -B tests/run_pc_scene_anisotropy_vulkan.py --backend vulkan-cpu
python -m pytest -q \
    tests/rendering/effects/test_effect_renderer_vulkan.py::test_effect_renderer_warmup \
    tests/rendering/materials/test_native_parameter_arena.py \
    tests/rendering/presentation/test_visual_scene.py::test_visual_target_leases_vulkan
python -B tests/run_no_game.py --group vulkan --compiler "${CXX:-clang++}"
