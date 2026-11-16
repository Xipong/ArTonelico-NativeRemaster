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
