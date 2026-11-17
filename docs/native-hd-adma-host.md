# HD PCM through ADMA, SPU2 mixing and the host callback

This isolated acceptance advances the previously supplied direct catalog-to-host
handoff. It uses the production lossless catalog, public SPU2 register writes
and DMA submission, actual `feed_input`, original-compatible tick/mix/ring path,
actual sink, extracted host `queue_audio`/`audio_callback`, production SoundPipe,
and the real SDL2 dummy-device callback thread.

For authored PCM16 and PCM24 WAV input, both SPU cores, two host buffer sizes,
and four output modes (32 combinations), the test checks:

- Planar 256-frame DMA chunks become correctly ordered stereo; core 1's input
  crosses the IOP mirrored-memory boundary.
- Startup alignment silence is preserved, all 2,304 supplied source frames
  drain through the queue, and the pending transfer completes exactly once.
- Signed per-channel input gain and master gain match an independent floor-
  division reference, including negative full-scale right-channel gain.
- The actual mixed sink reaches the callback in the right sample order, with
  zeros after underrun. PCM24 is converted to PCM16, not a 24-bit output claim.
- Background focus ramp drains normally: the 224-frame startup pad leaves
  16 nonzero source frames inside its 240-frame ramp (asserted explicitly).
  The earlier direct-host fixture covers the full nonzero ramp. Host
  discontinuity does not replay
  queued samples. Unknown catalog IDs preserve the supplied fallback planes.
- The production scalar clock ledger agrees with accepted/consumed/sink frames.

Kernel job scheduling and DMA/IRQ notification delivery are recorded by bounded
fixture stubs; the fixture drives the registered SPU tick handler at scheduled
cycle times. It does not run the general IOP kernel. SDL joins the callback
before captured buffers are examined; file I/O happens before device execution.
UBSan checks the compiled production path. No production behavior is changed.

Run `test_audio_hd_adma_host.py` with installed SDL2 paths in `AT1_SDL_INCLUDE`
and `AT1_SDL_LIBRARY`. Missing SDL inputs skip explicitly. Only authored sample
patterns are used; no game media, captured soundtrack or private executable is
included. This is a small test executable, not a game build/release.

## Remaining ownership gap

The catalog-to-IOP planar input is supplied by the fixture. It does not prove
which live AFS cue owns a mixed DMA contribution, execute the CRI/SIF producer,
or validate complete game pause/seek/save/load. It also does not establish real
hardware playback, listening quality, Dolby decoding or seamless live HD loops.
The earlier source-bound replacement and scheduler tests are complementary,
not an excuse to call this disconnected ownership link proven. Original
fallback remains intact and source-bound loops remain opt-in/default off.
