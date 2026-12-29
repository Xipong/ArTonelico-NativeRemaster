# Ar tonelico native runtime

This directory integrates **Ar tonelico Native Remaster** with the pinned
[TurboKurwaTwinEngine](https://github.com/Xipong/TurboKurwaTwinEngine) checkout in `core/`. The local
host, device bindings, scene authors and effects belong to AT. The EE translator,
shared execution, NativeScene and Vulkan belong to TurboKurwaTwinEngine. Fix shared behavior
in the engine repository and update the gitlink here. See the
[adapter boundary](../../AGENTS.md#граница-at-moe-и-turbokurwatwinengine).

- [Build the current native player](../../SOURCE-BUILD.md)
- [Native pipeline and remaining engine boundaries](../../docs/build/native-only-pipeline.md)
- [SOURCE and PLAYER packages](../../docs/build/portable-package.md)
- [Player settings and controls](../../docs/player/README.md)
- [VU0 compilation and differential checks](../../docs/runtime/vu0.md)
- [Diagnostic host and installed data](../../docs/runtime/native-file-io.md#загрузка-данных-в-диагностическом-host)
- [Static AOT diagnostics and frame capture](../../docs/runtime/aot-diagnostics.md)

The standalone `at1_engine`, translator, and runtime regression targets remain available for development. Building one of these targets does not produce a complete PLAYER. Use the root build instructions for the complete mandatory native profile.

## Origin and notices

The runtime was derived from [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp), which builds on [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) by Samir Nuri. Its [MIT license](LICENSE) and the repository [third-party notices](../../NOTICES.md) are retained.

Current subsystem contracts and developer instructions live in the repository [documentation catalog](../../docs/README.md). Imported project history remains in Git; it is not a second set of build instructions.
