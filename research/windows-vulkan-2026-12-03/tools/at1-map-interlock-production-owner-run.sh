#!/usr/bin/env bash
set -euo pipefail

shared=/home/lab/agent-work-main
source="$shared/tmp/at1-dec03-map-interlock-production"
obj="$shared/tmp/at1-dec03-map-interlock-production-fixture"
sdk="$shared/tmp/at1-dec03-map-interlock-production-sdk"
check="$shared/tmp/at1-dec03-map-interlock-validation"
engine="$source/upstream/runtime/engine/include"
r="$source/upstream/runtime/runtime"
cxx="$shared/toolchains/clang-18.1.3/usr/bin/clang++"
cd "$source"
flags=(-std=c++20 -O0 -UNDEBUG -ffp-contract=off -DPS2_GPU -ffunction-sections -fdata-sections -pthread
    "-I$obj" "-I$r/src/render/gpu" "-I$r/src" "-I$r/include" "-I$source/native" "-I$source/tests"
    "-I$engine" "-I$sdk/include" -DAT1_NATIVE_PC_ONLY)
taskset -c 0,1 "$cxx" "${flags[@]}" -c tests/rendering/presentation/native_motion_prefix_wgpu.cpp -o "$obj/native_motion_prefix_wgpu.o"
wraps=(at1HalEncoderBeginRenderPass at1HalSubmit at1HalDeviceCreateTexture at1HalEncoderCopyTextureToTexture
    at1HalQueueWriteRgba8MipChain at1HalComputePassDispatchWorkgroups at1HalRenderPassDrawWithState
    at1HalRenderPassDrawIndirectWithState at1HalRenderPassDrawIndirectCountWithState at1HalDeviceCreateRenderPipeline)
flags=()
for symbol in "${wraps[@]}"; do flags+=("-Wl,--wrap=$symbol"); done
"$cxx" "$obj"/*.o -Wl,--gc-sections "${flags[@]}" -pthread "$sdk/lib/libat1_wgpu_hal.so" -o "$obj/native-motion-prefix"
env PS2_GPU_BACKEND=vulkan AT1_TEST_SOFTWARE_ADAPTER=1 PS2_TILE_THREAD=0 PS2_GPU_SUBMIT_THREAD=0 \
    XDG_RUNTIME_DIR="$obj" XDG_CACHE_HOME="$obj/cache" LP_NUM_THREADS=2 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
    LD_LIBRARY_PATH="$check/layers/usr/lib/x86_64-linux-gnu" VK_LAYER_PATH="$check/layers/usr/share/vulkan/explicit_layer.d" \
    VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT \
    taskset -c 0,1 "$obj/native-motion-prefix" native-map-interlock 2>&1 | tee "$obj/owner-validation.log"
! rg -n 'Validation Error|SYNC-HAZARD|VUID' "$obj/owner-validation.log"
