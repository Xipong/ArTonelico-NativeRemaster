# WebGPU declarations for CPU tests

These are unmodified official headers for **wgpu-native v29.0.1.1**, the version
already pinned by `upstream/runtime/scripts/fetch_wgpu.sh`. `wgpu.h` comes from
commit `6aed50955d934ac36049ba8d002034841633ae02`; `webgpu.h` comes from its
`ffi/webgpu-headers` submodule at `673658bc2bd70ec39fc55ebe6bb0173cf6d0a603`.
The corresponding MIT and BSD 3-Clause licenses are included.

`manifest.json` records the original Git blob IDs, exact byte counts and SHA-256
digests. Updates must follow the runtime SDK pin and update these declarations,
licenses and manifest together. No generated or simplified API declarations are
substituted for the upstream headers.

Existing CPU fixtures compile the production GPU owner against these types and
their explicit fake C API implementations. They exercise uploads, cache lifetime,
bitplanes, submission ordering, presentation acknowledgement and device loss
without linking or launching WGPU. They do not test a driver, execute WGSL on a
GPU, render a game frame or measure GPU performance.

The actual game build continues to use its configured WGPU SDK and libraries.
Tests may use `AT1_WGPU_ROOT` to select another explicit SDK; their default is this
repository-local header directory.
