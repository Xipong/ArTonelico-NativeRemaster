# Ar tonelico native runtime

This directory contains the runtime and recompilers used by **Ar tonelico Native Remaster**. The maintained game target is the single embedded native PC player; the generic disc-to-game GUI, browser player, and their build entrypoints have been retired.

- [Build the current native player](../../SOURCE-BUILD.md)
- [Native pipeline and remaining engine boundaries](../../docs/build/native-only-pipeline.md)
- [SOURCE and PLAYER packages](../../docs/build/portable-package.md)
- [Player settings and controls](../../README-launcher.md)

The standalone `at1_engine`, translator, and runtime regression targets remain available for development. Building one of these targets does not produce a complete PLAYER. Use the root build instructions for the complete mandatory native profile.

## Origin and notices

The runtime was derived from [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp), which builds on [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) by Samir Nuri. Its [MIT license](LICENSE) and the repository [third-party notices](../../NOTICES.md) are retained.

Documents under `docs/` describe the imported upstream revision and are historical references, not supported Ar tonelico build or launch procedures. The current project guides linked above take precedence.
