# ADMA/noise compatibility import (2026-11-16)

Source: [ps2-native-recomp 82b8f2f8](https://github.com/exoteric33/ps2-native-recomp/commit/82b8f2f8e69a2c286886a1b9714798bf92190748).
MIT copyright notices for Samir Nuri and exoteric33 remain in
`upstream/runtime/LICENSE`. The production ADMA progress callback, input-ring
alignment, per-core noise generator and asset-free regression are adapted from
that commit. Its EE pending-interrupt changes are deliberately not imported in
this patch.

## Production effect and boundaries

- The running IOP DMA channel's MADR advances as SPU2 consumes each input piece,
  rather than standing at the start until completion. Stopped channels cannot
  be advanced by the callback.
- An empty stream begins with silence up to the next half-ring boundary. This
  preserves the 48 kHz sample clock while fixing when each half becomes owned
  and when DMA completion occurs. It changes the previous startup latency.
- Noise-enabled voices use the per-core generator instead of silent ADPCM data.
  Gaussian interpolation still applies to every non-noise voice. Native ADPCM,
  bulk sample-bank DMA, planar PCM and SIMD input mixing are retained.
- Zero-byte ADMA does not fabricate initial silence/data and retains its prior
  completion contract, a local guard beyond the upstream patch.
- Noise state uses the same reserved register words as upstream. No Voice/Core
  POD or serialized state framing is enlarged; reset clears it and the existing
  register serialization preserves it.

This is a compatibility correction to the remaining SPU2/IOP transport, **not**
replacement of CRI IRX transport by native host streams, and not proof that a
specific Ar tonelico sound issue is fixed. There is no live-game/device capture
in this evidence. Runtime validation with actual game assets remains required.

## Reproducible tests

Full runtime: build/run `ps2admaprogresstest` from `upstream/runtime` CMake.
Isolated Linux/MinGW CPU contract: `python -m pytest -q tests/test_upstream_adma_progress.py`.
Set `AT1_AUDIO_SANITIZE=1` for UBSan. The latter links actual production IOP CPU,
kernel event clock, DMA registers and SPU2; unrelated HLE installers and SIO2
peripherals are explicitly stubbed (unexpected SIO2 access aborts). It hashes
its inputs and writes a receipt in the test's temporary directory. It does not
claim a full runner/platform build.

The imported regression covers initial/periodic MADR progress, planar payload,
DMA done flags, plain DMA, and noise output. Local additions cover core 1,
stop/drain and idle/out-of-range callback handling. Existing native DSP tests
keep their independent PCM/scalar oracles; startup timing assertions now use
the aligned ring boundary rather than the old immediate-fill behavior.

## Validation in this change

On Linux CPU harnesses, the unmodified upstream regression fails against the
pre-import production sources (10 failed checks) and passes after adaptation.
The extended upstream regression also passes UBSan. Existing Gaussian PCM
quality: 44/44; full-mix public sink: 12/12; native input/scalar/save contract:
407/407; native decode, PCM publication, sample-bank DMA (86 checks), and
reverb reset/save (21 checks) regression runners pass. These are synthetic
CPU checks, not Windows runner or audible game validation.
