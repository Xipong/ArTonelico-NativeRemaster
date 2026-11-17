# HD PCM through the actual host callback boundary

`test_audio_hd_host.py` builds a small isolated acceptance executable, not the
game. It reads authored PCM16 and PCM24 stereo 48 kHz WAV fixtures through the
production `LosslessMusicCatalog`, then supplies that decoded PCM to the
production host queue in 32-frame batches. It extracts the actual
`queue_audio` and `audio_callback` bodies from `window.cpp` and links the current
`SoundPipe` and catalog. A real SDL2 **dummy** audio device calls the actual
callback on its device thread. The observer copies the returned device buffer;
it does not replace the production render or queue functions.

For 256- and 1024-frame requested buffers, both source precisions check:

- Direct output: every returned stereo sample exactly matches the independently
  calculated reference, then underrun samples are zero. PCM24 is rounded/clamped
  to the existing PCM16 mixer; it is not lossless 24-bit device output.
- Background mute: the current shared-channel 240-frame focus ramp is exact,
  followed by zeros, while the entire source is still consumed.
- Device discontinuity: queued stale PCM is discarded and cannot reappear.
- Rejected catalog identity: both supplied fallback planes stay untouched and
  the caller-supplied fallback reaches the callback unchanged.

The device is initially paused. Inputs and expected samples are prepared
before it runs; capture storage is bounded, and samples are checked only after
SDL has joined the callback on close. File reads remain outside the audio
callback. Crash bookkeeping and push logging are inert test telemetry stubs;
Direct mode's host notification overlay is explicitly absent. UBSan is enabled.

Set `AT1_SDL_INCLUDE` and `AT1_SDL_LIBRARY` to installed SDL2 headers/library.
Missing SDL2 inputs produce an explicit skip. Fixtures contain only authored
sample patterns, including PCM24 boundaries and half-way rounding cases. No
original game assets, output recordings or extracted generated code are saved
in the repository.

## What this does not establish

The interleaving and catalog-to-host handoff are supplied by the test. The game
normally reaches `queue_audio` through its sound-chip/mixer path; that guest
mixer/DMA link is **not** executed here. This acceptance is not a whole-game HD
replacement run, real hardware/device qualification, audible listening test,
latency benchmark, or proof of live loop seams. Adaptive output is outside its
sample-exact claim. The original fallback and loop default-off policy are
unchanged. Combine this with source-bound game pipeline evidence without
calling disconnected boundaries a fully proven end-to-end playback path.
