# WebGPU C declarations

The game and tests share these C declarations. The implementation is
`native/hal`, a project-owned adapter directly over wgpu-hal. No wgpu-native or
wgpu-core library is used or downloaded.

`webgpu.h` comes from webgpu-headers commit
`673658bc2bd70ec39fc55ebe6bb0173cf6d0a603`; the native extension declarations in
`wgpu.h` come from wgpu-native commit
`6aed50955d934ac36049ba8d002034841633ae02` (v29.0.1.1). Their original BSD 3-Clause
and MIT licenses remain beside them. The upstream origin of declarations does
not select the implementation. `manifest.json` records exact source identities,
byte counts and checksums, including the small project extension appended to
`wgpu.h`: the HAL implementation identity query.

Production builds the direct HAL adapter from its checked-in Cargo.lock.
CPU fixtures may provide their own fake implementations of these declarations;
GPU fixtures must use the same HAL library as production.
