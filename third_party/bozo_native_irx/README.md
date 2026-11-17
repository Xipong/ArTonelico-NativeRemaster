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

## Optional native control host

Also imported from the same pinned MIT revision: `runtime/native/compiled_libraries.cpp`,
its public header, and the `audio/{libsd,mixer,port_stream}` sources/headers.
The generic audio implementations are unchanged and retain notices. The
compiled-libraries implementation is adapted: the foreign dispatcher dependency
is removed, and unqualified `cdvdman`/`ioman` service branches are removed so they
fail closed. CRI_ADXI imports neither library.

`include/bozo/libs/libraries.h` is an AT1-owned **narrow compatibility interface**,
not Bozo's full Libraries implementation. It provides bounded non-owning EE RAM,
an explicit monotonic clock, and session-owned SIF maps. `host_services.cpp`
reuses the MIT Heap implementation with attribution. These types never own
or clear the production global SIF map. The mixer stays private to the session;
there is no audio-device output, no global PCM registration and no playback
switch in this target.
