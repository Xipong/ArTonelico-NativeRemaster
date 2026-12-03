#!/usr/bin/env bash
set -euo pipefail

shared=/home/lab/agent-work-main
checked="$shared/tmp/at1-dec03-map-interlock"
work="$shared/tmp/at1-dec03-map-interlock-validation"
source="$work/source"
dump="$work/shader-sdk"
tools="$shared/toolchains"
rust="$tools/at1-rust-1.97.1"
if [[ ! -d "$source" ]]; then
    git -C "$checked" worktree add --detach "$source" 9c5f04de6c2b97d5c24c76a75d963bc6155bba80
fi
cd "$source"
python3 - <<'PY'
from pathlib import Path
path = Path("native/hal/src/interlock.rs")
old = '        lower(&words, &ordered_images).ok_or("unexpected SPIR-V shape for ordered fragment".into())'
new = '''        let result=lower(&words, &ordered_images).ok_or("unexpected SPIR-V shape for ordered fragment".to_owned())?;
        if let Some(path)=std::env::var_os("AT1_QA_LOCAL_SPIRV_OUTPUT") {
            let bytes: Vec<_>=result.iter().flat_map(|word| word.to_le_bytes()).collect();
            std::fs::write(path,bytes).map_err(|error| error.to_string())?;
        }
        Ok(result)'''
content = path.read_text()
if new not in content:
    assert content.count(old) == 1
    path.write_text(content.replace(old,new))
PY
export PATH="$rust/bin:$PATH"
export CARGO_HOME="$rust/cargo"
export LIBCLANG_PATH="$tools/clang-18.1.3/usr/lib/llvm-18/lib"
export RUSTFLAGS="--sysroot=$rust/sysroot"
export CARGO_NET_OFFLINE=true
"$shared/scripts/agent-python" tools/build_wgpu_hal.py --project "$source" \
    --target-dir "$tools/at1-hal-target/native-pr-integration-linux-build" --sdk "$dump" --jobs 3

obj="$shared/tmp/at1-dec03-map-interlock-fixture"
binary="$work/native-motion-prefix"
wraps=(at1HalEncoderBeginRenderPass at1HalSubmit at1HalDeviceCreateTexture at1HalEncoderCopyTextureToTexture
    at1HalQueueWriteRgba8MipChain at1HalComputePassDispatchWorkgroups at1HalRenderPassDrawWithState
    at1HalRenderPassDrawIndirectWithState at1HalRenderPassDrawIndirectCountWithState at1HalDeviceCreateRenderPipeline)
flags=()
for symbol in "${wraps[@]}"; do flags+=("-Wl,--wrap=$symbol"); done
"$tools/clang-18.1.3/usr/bin/clang++" "$obj"/*.o -Wl,--gc-sections "${flags[@]}" -pthread "$dump/lib/libat1_wgpu_hal.so" -o "$binary"
export LD_LIBRARY_PATH="$dump/lib:$work/layers/usr/lib/x86_64-linux-gnu"
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json
export LP_NUM_THREADS=2
export XDG_RUNTIME_DIR="$obj"
export XDG_CACHE_HOME="$obj/cache"
export PS2_GPU_BACKEND=vulkan
export AT1_TEST_SOFTWARE_ADAPTER=1
export PS2_TILE_THREAD=0
export PS2_GPU_SUBMIT_THREAD=0
export AT1_VULKAN_MAP_INTERLOCK_QA=1
export AT1_QA_LOCAL_SPIRV_OUTPUT="$work/map-ordered.spv"
export VK_LAYER_PATH="$work/layers/usr/share/vulkan/explicit_layer.d"
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
export VK_LOADER_DEBUG=layer
set +e
taskset -c 0,1 "$binary" native-map-interlock >"$work/software-validation.log" 2>&1
fixture_status=$?
set -e
"$work/tools/usr/bin/spirv-val" --target-env vulkan1.3 "$AT1_QA_LOCAL_SPIRV_OUTPUT"
"$work/tools/usr/bin/spirv-dis" "$AT1_QA_LOCAL_SPIRV_OUTPUT" -o "$work/map-ordered.spvasm"
rg -n 'OpExecutionMode|Coherent|OpBeginInvocation|OpEndInvocation|OpKill' "$work/map-ordered.spvasm"
rg -n 'PASS modeled|Validation Error|SYNC-HAZARD|VUID|Insert instance layer' "$work/software-validation.log"
exit "$fixture_status"
