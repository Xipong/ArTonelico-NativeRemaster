#!/usr/bin/env bash
set -euo pipefail

checkout=$1
workspace=$(cd -- "$(dirname -- "$0")" && pwd)
shared=/home/lab/agent-work-main
sdk="$shared/toolchains"

# The usual SDK lock protects CMD's system-wide UNC pushd mappings. This
# experiment compiles entirely in private C: working directories and uses no
# UNC process working directory. Reuse the same read-only tool executables.
local_root=/mnt/c/AT1-lab/at1-b
mkdir -p "$local_root"
run=$(mktemp -d "$local_root/hardware-XXXXXXXX")
isolated_sdk=${AT1_WINDOWS_REUSE_SDK:-$(mktemp -d "$shared/tmp/at1-hardware-sdk-XXXXXXXX")}
for path in llvm-mingw cmake-windows ninja-windows ps2-native-deps at1-hal-target; do
    if [[ -L $isolated_sdk/$path ]]; then
        [[ $(readlink -f "$isolated_sdk/$path") == "$(readlink -f "$sdk/$path")" ]]
    else
        ln -s "$sdk/$path" "$isolated_sdk/$path"
    fi
done
mkdir "$run/obj" "$run/out" "$run/cache"
export AGENT_RUN_DIR="$run" AGENT_OBJ_DIR="$run/obj" AGENT_OUT_DIR="$run/out"
export AT1_WINDOWS_ISOLATED_SDK="$isolated_sdk"
export AT1_WINDOWS_LOCAL_CACHE=${AT1_WINDOWS_REUSE_CACHE:-$run/cache}
export AT1_WINDOWS_TRIAL_JOBS=4

bash "$workspace/at1-native-archive-build.sh" "$checkout" "$run/out/player" \
    "$shared/tmp/at1-dec03-pr233-archive-cache-player"
wslpath -w "$run/out/player" > "$workspace/at1-runs/hardware-root.txt"
