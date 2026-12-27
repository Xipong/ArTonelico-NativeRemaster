# Distribution notices

This is an unofficial native port. Original game data and third-party artwork retain their respective rights. The native PLAYER includes recompiled game code and any game/localization payloads explicitly supplied to its exporter. Licenses for the port do not grant rights to those assets.

The Git repository includes some game/localization files as documented in `game-data/README.md`. SOURCE export excludes retail ELF, generated game C++, compiled localization payloads and original game data. A SOURCE archive and the Git checkout therefore have different inventories.

The pinned PS2NativeRuntime checkout records source revisions and additional notices in `upstream/runtime/core/PROVENANCE.md`. The runtime derives from exoteric33/ps2-native-recomp; its license and IPU attribution are retained in `licenses/runtime` and the corresponding runtime source files. Runtime xxHash and bundled audio decoder sources retain their own notices.

The supported player uses the project's native Vulkan renderer using ash and gpu-allocator. The external PCSX2 GS adapter, its vendor source tree and its dependency bundle have been removed. Project-owned HD replacement naming adapters remain part of the native renderer and preserve their source comments and format attribution.

PLAYER export includes SDL2, LLVM/MinGW, ash/gpu-allocator and locked dependency notices under `licenses/`. Fonts retain their SIL OFL and author notices under `assets/fonts`. The project Vulkan header includes declarations derived from work by the WebGPU-Native and gfx-rs developers. Their licenses are in `licenses/renderer`. Vulkan API declarations are supplied by the pinned Rust ash dependency; its license is included with the locked Rust dependency notices.

Windows system libraries and GPU drivers are operating-system prerequisites. Distribute the built PLAYER with its matching SOURCE and the notices for all actually bundled dependencies.
