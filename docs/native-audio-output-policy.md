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

Open **System → PC settings → Audio settings → Audio**, choose Adaptive or Direct, then Apply /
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


## Audio settings view: background policy and requested buffer

The original System page now has a dedicated **Audio settings** view: Audio mode,
Background, Buffer (restart), More settings and Basic settings, plus the existing
Apply/Keep/Cancel transaction. Its three-view pointer/keyboard identity is explicit:
changing views revokes stale row clicks and navigation leases. Page navigation is
confirm/click only, not mouse-wheel editing. Short EN/RU explanations distinguish
Adaptive/Direct, background policy and the small-buffer underrun tradeoff.

**Background: Play** is the unchanged default. **Mute** fades only final output
samples down/up over 240 source-rate frames (5 ms), with the same gain for both
channels. The pipe keeps consuming source PCM, advancing its position and applying
normal pacing while unfocused; focus return does not replay music accumulated in
an abandoned queue. This output-only ramp also applies in Direct mode; outside
explicit muting/unmuting Direct retains its existing sample-exact behavior. Source
capture stays before the gate; the heard-output tap captures the gated output.
The setting does not request game pause, restart music or change original clocks.

**Buffer (restart)** selects requested SDL callback frames: 256, 512, 1024 or 2048.
Default remains 1024. It is frozen at startup and retained across device replug;
changing/saving the row does not reopen the running device. A smaller request can
increase underrun risk and is not a promise of actual device or end-to-end latency.
The callback format remains PCM16 stereo 48 kHz; device/OS conversion is unchanged.

Both values persist through the same canonical settings transaction and survive
unrelated graphics/music-pack edits. Cancel/focus-loss/timeout and failed-save
rollback retain their existing recovery rules; a failed window restoration stays
in Retry restore instead of falsely committing the pending audio choice.
Equivalent launcher options are `--background-audio play|mute` and
`--audio-buffer 256|512|1024|2048`, or INI `background_audio` / `audio_buffer`.
Older snapshots with unknown fields preserve saved keys rather than resetting them.

Targeted evidence includes real SDL dummy callbacks at all four requested sizes,
Direct/Adaptive background gate/focus return, close/reopen and stale-PCM rejection;
actual host-route/settings save/cancel/recovery tests; and the original source-bound
System lifecycle plus presented-PC third-view mouse/wheel/lease tests. No physical
Windows focus/replug, subjective listening or live-game acceptance is claimed.

## Named output (next launch)

The optional native Windows frontend (`ArTonelicoLauncher.exe --frontend`) has a
Unicode audio-output name field and a System default reset button. Save applies
on next launch; Cancel leaves the saved choice untouched. It is not an output
selector inside the original System menu. Obtain exact names without a game/disc:

```
ArTonelico.exe --list-audio-devices
ArTonelicoLauncher.exe --audio-device "Headphones (USB Audio)"
```

The runtime inventory emits UTF-8 JSON `at1-audio-outputs-v1`, with each playback
name and a `unique` flag. It never enumerates capture devices or opens playback.
`enumeration_available:false` means explicit selection is unavailable on that
backend, not necessarily that system-default playback is unavailable. The same
choice persists as `audio_device` in launcher INI; empty means system default
and clears an inherited `PS2_AUDIO_DEVICE` selection. CLI overrides INI. Graphics,
mode, background and buffer edits preserve the device choice.

A nonempty choice must exactly match one enumerated UTF-8 name. Invalid Unicode,
control characters, surrounding ASCII spaces and names over 1024 UTF-8 bytes
are rejected. Duplicate or unavailable names remain silent and retry through
existing hotplug recovery: they never silently switch to another device or the
speakers. Enumeration is checked again before the newly opened, paused device
can start. The empty default request preserves the previous SDL default behavior,
including backends without named enumeration. The callback does no enumeration
or string access; selection and device ownership remain on the SDL owner thread.

Names are SDL/OS friendly names, not stable hardware IDs. Renaming a device needs
an updated setting; identical names cannot be disambiguated. An OS reusing a name
for different hardware is not detectable here. No exclusive-output or physical
route guarantee is made. Targeted tests exercise the production adapter/inventory
with real SDL dummy callbacks and injected enumeration, Unicode, duplicate names,
mid-open changes, missing/reappearing selection and default behavior. Physical
Windows device selection and frontend layout remain unqualified.
For safety, an inventory containing any malformed or INI-unrepresentable device
name is rejected as a whole, including an unrelated device with surrounding
ASCII spaces or a name beyond the limit. Named selection then stays silent;
explicit system-default selection remains available.

### Original System output choice (restart)

Original System → PC settings → Audio settings now offers **Output (restart)**
in the previous duplicate More settings slot. Basic settings still returns to
video settings, from which More settings is available. Left/right or wheel cycles
system default and unique SDL names that fit the original ASCII-only 30-glyph
widget. The selected name is shown in the help line. Names over 30 bytes or with
non-ASCII characters remain selectable in the Unicode launcher frontend; the
original page honestly shows `Full name: launcher frontend` for those saved values.
Opening or changing unrelated settings never replaces that exact saved identity.

If the edits affect only next-launch settings (for example, Output and Buffer),
**Save for restart** writes them in one step without opening or closing a device.
If the player also edits a live setting such as Background, Preview and Keep
apply to the whole selection; cancel, timeout or focus loss discards the preview.
The startup device remains frozen, including on hotplug recovery, until restart.
A missing/custom selection moves to explicit Default only when the user adjusts
the output row. An unavailable inventory offers Default only, with an explanatory
message. Duplicate names are never offered; unique names are sorted for predictable
cycling. A device disappearing after selection remains a named request on disk
and therefore follows the silent, no-default-redirect recovery policy next launch.
