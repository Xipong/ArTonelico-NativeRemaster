# Direct versus adaptive host audio

## Use

```powershell
.\ArTonelicoLauncher.exe --audio-mode direct
.\ArTonelicoLauncher.exe --music-pack "music-pack\manifest.txt" --audio-mode direct
```

Or set `audio_mode=direct` under `[launcher]` in the selected UTF-8 launcher INI.
`adaptive` remains the default; use `--audio-mode adaptive` to restore it. This is
a startup setting, not an in-game hot switch. The launcher validates the value and
writes the explicit child environment after sanitizing inherited `PS2_*` options.
A dry-run plan exposes the chosen `PS2_AUDIO_STRETCH` and `PS2_NO_BEEP` values.

- **Adaptive:** existing linked-stereo WSOLA can slow sound without lowering pitch
  when the game runs slowly. Original short host notification tones remain enabled.
- **Direct:** SoundPipe copies accepted sample pairs without its time stretch or
  edge fades. Only host notification tones are disabled; original game effects,
  mixing, volume and pause/stop behavior remain. If production falls behind, the
  device receives silence, not invented/interpolated samples. Overrun/backpressure
  and reset flushing retain their existing policies. Direct can therefore reveal
  stutters that adaptive mode conceals; it does not fix slow game execution.

Neither option changes simulation speed, enables unqualified music loops or
replaces the sound engine. Without a replacement pack it applies to original game
sound. With a pack, unsupported or failed replacement bindings keep original PCM.

## Actual path and bit-depth limit

The current game replacement hook writes PCM16 stereo before the existing EE
queue publication. The original IOP/CRI/SPU2 transport and game DSP remain owners.
SPU2 mixes both cores and clamps the final interleaved output to signed 16 bits.
`system::set_audio_sink` connects that output to host `queue_audio`, SoundPipe and
the SDL callback. SDL is requested as **48000 Hz, two channels, AUDIO_S16SYS**.
SDL/OS/device conversion may still occur beyond that application boundary.

Accordingly, the source catalog accepts only PCM16/stereo/48000-Hz WAV or native
FLAC. It rejects 24-bit, 32-bit/float, other rates and other channel layouts instead
of silently quantizing/downmixing/resampling. FLAC is lossless storage, not proof
of higher recording quality. No extra lossy codec is introduced, but the current
pipeline is **not a 24-bit/96-kHz or end-to-end bit-perfect output path**. Supporting
that requires a different verified high-precision mix/output boundary, preserving
real game gain, transitions, loop clock, effects and fallback. Merely adding a
24-bit decoder would not provide it.

Direct mode avoids host WSOLA and host notification mixing, which is useful for
checking phase-bearing stereo content. It is **not Dolby Pro Logic II
certification**, discrete surround rendering, or proof that the system's audio
settings/device preserve the original matrix signal. Live A/B listening through
the intended decoder is still required. Do not label a successful source decode
or metadata check a completed native sound-engine replacement.

## Checks

The test uses the actual production SoundPipe/Stretcher implementation with
stretching disabled: 1200 varying producer/device blocks, exact signed sample
comparison (including anti-phase stereo and extremes), underrun zero filling,
flush/restart and unilateral impulses with no crossfeed. It verifies tempo stays
one and no frames are stretched. Separate tests exercise the actual launcher plan
fragment, default/explicit modes, invalid values, INI parsing and header mirrors.
These deterministic tests are not physical-device or live-game qualification.

## Output removal and reconnection

The window owner now handles SDL2 output-device removal and retries the default
output without restarting the game. A matching removed device is closed before
another is opened. Microphone events and unrelated device IDs are ignored; adding
an output does not steal an already working device. Missing output keeps the game
clock-paced, with bounded retry intervals rather than a queue-dependent wait.
Shutdown disables retries even when no device is connected.

[SDL2 close waits for the callback to finish](https://wiki.libsdl.org/SDL2/SDL_CloseAudioDevice).
No audio lock is held while closing. Newly opened devices are kept paused until
the existing SoundPipe has an atomic output-discontinuity request pending, then
resumed. The first callback discards old queued sound and old adaptive fade/tempo
history; an interrupted host notification tone is canceled too. Original game
transport, decoder state and source counters are not rewound or restarted. This
intentionally drops unheard sound instead of replaying an old scene after replug.
The callback format remains PCM16 stereo/48 kHz for both Direct and Adaptive.

Tests cover missing output/backoff, capture/unrelated events, duplicate removal,
SDL ID reuse and shutdown. A real SDL2 **dummy** device executes the production
open/close/resume adapter and notification mixer across simulated remove/add
notifications, in Direct and Adaptive modes. Actual callback quiescence, first
silence, stale-tone cancellation and resumed sound are checked alongside the real
SoundPipe. This is not a physical USB/Bluetooth replug or Windows backend test,
and no claim is made that a new OS default always produces a removal notification.

## Change audio mode in the original System page

Open **System → PC settings → Audio**, choose Adaptive or Direct, then Apply /
preview and Keep changes. Scale remains under More settings. The selected audio
row explains the tradeoff: Adaptive smooths game slowdowns using time stretching;
Direct leaves the PCM sample sequence unchanged but can produce gaps on underrun.
Original game music/effects and their volume controls remain on their existing path.

Editing a row does not change playback. Apply requests the new mode; the callback
switches at a block boundary and discards queued old-mode samples/fade history.
This deliberate transition can cause a short silent gap. It does not restart the
game, native music source, source counters or device. Same-mode requests do not
flush the queue. Direct suppresses host notification tones, not original effects.

Keep saves `audio_mode` through the canonical launcher settings transaction.
Cancel, preview timeout, focus loss and a failed/conflicting save request the
previous mode through the same setter. The setting is still controllable while
the audio device is absent and applies when output returns. Restart restores the
saved choice; no experimental lossless loop switch is changed. The music-pack
file picker remains in the optional launcher frontend, not this System row.

Evidence: callback-boundary UBSan tests exercise both directions, exact direct
resume, unchanged-mode queues and concurrent host requests. Extracted production
System routing plus real settings/SoundPipe tests cover Apply/Keep/Cancel,
timeout/focus rollback, save conflict and preservation of the music-pack path.
The existing source-bound System lifecycle/selector tests and presented-PC mouse
consumer exercise the new row mapping. This is not a Windows/live gameplay or
physical-device listening qualification.
