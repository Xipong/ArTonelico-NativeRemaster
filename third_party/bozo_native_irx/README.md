# BozoEngine native IRX build tools

Unmodified MIT source from TheBozos/BozoEngine, commit
`c4fadec01b475d95d0613fe6bf74a0d778da408d`:

- `tools/native_irx/relocate.py`
- `tools/native_irx/recompile.py`
- `runtime/include/bozo/native/compiled_irx.h`
- `LICENSE`

Used by `tools/prepare_native_audio_irx.py` for **offline**, pinned retail module
preparation and compile qualification. These generic tools are not a hardened
untrusted-ELF parser: invoke the pinned wrapper for game input. No game-derived
binary or generated source belongs in this directory or in source control.
The ABI header supports compile qualification; no native transport is enabled
by vendoring it. A runtime adapter and callback/queue validation remain required.
