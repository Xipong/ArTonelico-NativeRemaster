# Distribution notices

This is an unofficial native port. Original game data and third-party artwork retain their respective rights. The native PLAYER includes recompiled game code and any game/localization payloads explicitly supplied to its exporter. Licenses for the port do not grant rights to those assets.

The Git repository includes some game/localization files as documented in `game-data/README.md`. SOURCE export excludes retail ELF, generated game C++, compiled localization payloads and original game data. A SOURCE archive and the Git checkout therefore have different inventories.

The runtime derives from exoteric33/ps2-native-recomp; its license and IPU attribution are retained in `licenses/runtime` and the corresponding runtime source files. Runtime xxHash and bundled audio decoder sources retain their own notices.

The supported player uses the project's native Vulkan renderer using ash, Naga and gpu-allocator. The external PCSX2 GS adapter, its vendor source tree and its dependency bundle have been removed. Project-owned HD replacement naming adapters remain part of the native renderer and preserve their source comments and format attribution.

PLAYER export includes SDL2, LLVM/MinGW, ash/Naga/gpu-allocator and locked dependency notices under `licenses/`. Fonts retain their SIL OFL and author notices under `assets/fonts`. The project Vulkan header includes declarations derived from work by the WebGPU-Native and gfx-rs developers. Their licenses are in `licenses/renderer`. The C interface ships the unmodified Khronos Vulkan-Headers core and platform headers from v1.3.216 (commit 3ef4c97fd6ea001d75a8e9da408ee473c180e456), under Apache-2.0 in that directory.

Windows system libraries and GPU drivers are operating-system prerequisites. Distribute the built PLAYER with its matching SOURCE and the notices for all actually bundled dependencies.
