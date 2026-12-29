# Distribution notices

This is an unofficial native port. Original game data and third-party artwork retain their respective rights. The native PLAYER includes recompiled game code and any game/localization payloads explicitly supplied to its exporter. Licenses for the port do not grant rights to those assets.

The Git repository includes some game/localization files as documented in `game-data/README.md`. SOURCE export excludes retail ELF, generated game C++, compiled localization payloads and original game data. A SOURCE archive and the Git checkout therefore have different inventories.

The pinned TurboKurwaTwinEngine checkout records source revisions and additional notices in `upstream/runtime/core/PROVENANCE.md`. The runtime derives from exoteric33/ps2-native-recomp; its license and IPU attribution are retained in `licenses/runtime` and the corresponding runtime source files. Runtime xxHash and bundled audio decoder sources retain their own notices.

The player renders with Vulkan through ash and gpu-allocator. TurboKurwaTwinEngine lists the Rust dependencies in `upstream/runtime/core/engine/vulkan/Cargo.lock`. HD texture naming code retains its format attribution in the source.

PLAYER includes SDL2, LLVM/MinGW and Vulkan dependency notices under `licenses/`. Font licenses and author credits are under `assets/fonts/`.

Windows system libraries and GPU drivers are operating-system prerequisites. Distribute the built PLAYER with its matching SOURCE and the notices for all actually bundled dependencies.
