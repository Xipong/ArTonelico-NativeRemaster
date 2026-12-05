#!/usr/bin/env bash
set -euo pipefail
shared=/home/lab/agent-work-main
sdk="$shared/toolchains"
sdk_root=${AT1_WINDOWS_ISOLATED_SDK:-$sdk}
rust="$sdk/at1-rust-1.97.1"
export PATH="$rust/bin:$PATH"
export CARGO_HOME="$rust/cargo"
export RUSTFLAGS="--sysroot=$rust/sysroot"
export LIBCLANG_PATH="$sdk/clang-18.1.3/usr/lib/llvm-18/lib"
crt="$sdk/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/include"
export BINDGEN_EXTRA_CLANG_ARGS="-resource-dir=$LIBCLANG_PATH/clang/18 -isystem $crt"
export AT1_HAL_DLLTOOL="$rust/mingw/usr/bin/x86_64-w64-mingw32-dlltool"
translator="$shared/projects/ArTonelico-NativeRemaster/build/local-translator"
translator="$translator/95366d94f2a52570b396/executables/4e213beb90fdce99ea5a6751bb0fcbf186a97b834024fd90d8625290471172a0/eerecomp"
elf="$shared/builds/ArTonelicoNative/private/game-data/retail-2f0a3fe2-components/boot.elf"
archive_args=()
if [[ -n ${3:-} ]]; then archive_args=(--game-cache "$3"); fi
cache_args=()
if [[ -n ${AT1_WINDOWS_LOCAL_CACHE:-} ]]; then cache_args=(--cache-dir "$AT1_WINDOWS_LOCAL_CACHE"); fi
runner=("$shared/scripts/agent-python" tools/build_windows.py)
if [[ -n ${AT1_CROSS_BUILD_BRIDGE:-} ]]; then
  runner=("$shared/scripts/agent-python" "$(dirname -- "$0")/at1-cross-build-interop.py"
    build "$AT1_CROSS_BUILD_BRIDGE" tools/build_windows.py)
fi
cd "$1"
"${runner[@]}" \
  --runtime upstream/runtime --translator "$translator" --elf "$elf" \
  --generated "$AGENT_OUT_DIR/generated" --destination "$2" \
  --sdk-root "$sdk_root" --cmd /mnt/c/Windows/System32/cmd.exe --jobs "${AT1_WINDOWS_TRIAL_JOBS:-10}" \
  "${archive_args[@]}" "${cache_args[@]}"
