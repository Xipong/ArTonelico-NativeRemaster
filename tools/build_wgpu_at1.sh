#!/usr/bin/env bash
# The Windows GNU target, MinGW dlltool and libclang must be available.
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=${AGENT_OBJ_DIR:?run through agent-storage}/wgpu-at1
out=${AGENT_OUT_DIR:?run through agent-storage}
target=x86_64-pc-windows-gnu
native_version=v29.0.1.1
core_version=29.0.3
mkdir "$work"
cd "$work"

git -c advice.detachedHead=false clone --depth 1 --branch "$native_version" \
    https://github.com/gfx-rs/wgpu-native.git native
test "$(git -C native rev-parse HEAD)" = 6aed50955d934ac36049ba8d002034841633ae02
git -C native submodule update --init --depth 1 ffi/webgpu-headers
curl --fail --location --silent --show-error --retry 3 \
    "https://static.crates.io/crates/wgpu-core/wgpu-core-$core_version.crate" -o wgpu-core.crate
printf '%s  %s\n' 02da3ad1b568337f25513b317870960ef87073ea0945502e44b864b67a8c77b7 wgpu-core.crate | sha256sum --check
tar -xf wgpu-core.crate
patch -d "wgpu-core-$core_version" -p1 --fuzz=0 < "$repo/third_party/wgpu_at1/single-dispatch.patch"

cat >> native/Cargo.toml <<EOF

[patch.crates-io]
wgpu-core = { path = "../wgpu-core-$core_version" }
EOF
# Cargo changes the core entry's source from crates.io to the checked patch.
cargo metadata --manifest-path native/Cargo.toml --format-version=1 --filter-platform "$target" > "$work/metadata.json"
WGPU_NATIVE_VERSION="$native_version" cargo rustc --manifest-path native/Cargo.toml \
    --locked --release --target "$target" --crate-type staticlib \
    --no-default-features --features vulkan,wgsl,spirv,dx12
cp "native/target/$target/release/libwgpu_native.a" "$out/libwgpu_native.a"
sha256sum "$out/libwgpu_native.a"
