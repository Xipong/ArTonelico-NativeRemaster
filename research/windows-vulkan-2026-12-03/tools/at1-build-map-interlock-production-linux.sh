#!/usr/bin/env bash
set -euo pipefail

shared=/home/lab/agent-work-main
tools="$shared/toolchains"
rust="$tools/at1-rust-1.97.1"
export PATH="$rust/bin:$PATH"
export CARGO_HOME="$rust/cargo"
export LIBCLANG_PATH="$tools/clang-18.1.3/usr/lib/llvm-18/lib"
export RUSTFLAGS="--sysroot=$rust/sysroot"
export CARGO_NET_OFFLINE=true
export BINDGEN_EXTRA_CLANG_ARGS="-resource-dir=$LIBCLANG_PATH/clang/18"

checkout="$shared/tmp/at1-dec03-map-interlock-production"
sdk="$shared/tmp/at1-dec03-map-interlock-production-sdk"
cd "$checkout"
"$shared/scripts/agent-python" tools/build_wgpu_hal.py --project "$checkout" \
    --target-dir "$tools/at1-hal-target/native-pr-integration-linux-build" --sdk "$sdk" --jobs 3
sha256sum -- "$sdk/lib/libat1_wgpu_hal.so"
