#!/usr/bin/env bash
set -euo pipefail
shared=/home/lab/agent-work-main
workspace=$(cd -- "$(dirname -- "$0")" && pwd)
previous="$workspace/../new-chat/work"

if [[ ${1:-} == in-storage ]]; then
    name=$2
    checkout=$3
    if [[ $name == runtime-trials ]]; then
        export CARGO="$shared/tmp/at1-dec03-vulkan-acquire-build-config/cargo"
    fi
    if [[ $name == refined || $name == ready-depth || $name == wave-overlap ]]; then
        bash "$workspace/at1-native-archive-build.sh" "$checkout" "$AGENT_OUT_DIR/player" \
            "$shared/tmp/at1-dec03-pr233-archive-cache-player"
    else
        bash "$previous/at1-native-scene-build.sh" "$checkout" "$AGENT_OUT_DIR/player"
    fi
    wslpath -w "$AGENT_OUT_DIR/player" > "$workspace/at1-runs/$name-root.txt"
    for ((attempt=0; attempt<270; ++attempt)); do
        [[ ! -e "$workspace/at1-runs/$name-done" ]] || exit 0
        sleep 10
    done
    exit 0
fi

mkdir -p "$workspace/at1-runs"
if [[ -n ${3:-} ]]; then
    for ((attempt=0; attempt<270; ++attempt)); do
        [[ ! -s "$workspace/at1-runs/$3-root.txt" ]] || break
        sleep 10
    done
    [[ -s "$workspace/at1-runs/$3-root.txt" ]]
fi
exec "$shared/scripts/agent-storage" run --task "at1-$1" -- bash "$0" in-storage "$@"
