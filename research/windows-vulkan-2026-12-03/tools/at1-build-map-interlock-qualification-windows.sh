#!/usr/bin/env bash
set -euo pipefail

shared=/home/lab/agent-work-main
sdk="$shared/toolchains"
rust="$sdk/at1-rust-1.97.1"
export PATH="$rust/bin:$PATH"
export CARGO_HOME="$rust/cargo"
export RUSTFLAGS="--sysroot=$rust/sysroot"
export LIBCLANG_PATH="$sdk/clang-18.1.3/usr/lib/llvm-18/lib"
crt="$sdk/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/include"
export BINDGEN_EXTRA_CLANG_ARGS="-resource-dir=$LIBCLANG_PATH/clang/18 -isystem $crt"
export AT1_HAL_DLLTOOL="$rust/mingw/usr/bin/x86_64-w64-mingw32-dlltool"
export CARGO_NET_OFFLINE=true

checkout="$shared/tmp/at1-dec03-bank-ee-map-production"
workspace=$(cd -- "$(dirname -- "$0")" && pwd)
cd "$checkout"
archive=$("$shared/scripts/agent-python" tools/build_wgpu_hal.py --project "$checkout" \
    --target x86_64-pc-windows-gnu --target-dir "$sdk/at1-hal-target/shared-v1" --jobs 3 \
    --linker "$sdk/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe")
{
    git rev-parse HEAD
    printf '%s\n' "$archive"
    sha256sum -- "$archive"
    file -- "$archive"
} | tee "$workspace/at1-runs/map-interlock-qualification-hal-receipt.txt"
