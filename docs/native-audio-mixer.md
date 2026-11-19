# Native audio mixing and timeline ownership

## Active production path

Original ADX and selected WAV/FLAC replacements enter the same game-owned PCM
queue. The replacement adapter commits staged samples only after checking the
original cue, decoded frame position, channel layout and loop geometry. It does
not run an independent audio player. CRI consumes that queue and sends planar
PCM through the original ADMA transport. Native SPU voices, streamed PCM and
the original wet/reverb contribution meet in `spu2.cpp::tick`.

The final stereo summing step now uses `audio::native_pcm::StereoMixer` in
`runtime/src/iop/native_pcm.hpp`. This is the shipping output path:

- Each input applies its own signed Q15 left/right gain before summing.
- A 64-bit stereo accumulator keeps headroom until all contributions are added.
- PCM16 saturation happens once at final output. Loud opposing inputs therefore
  cancel before clipping; negative gains preserve their phase inversion.
- The separate core-zero diagnostic/IRQ ring keeps its existing independently
  clamped value. Its contents, original wet processing and 32-frame IOP tick
  schedule are unchanged.
- The final PCM goes through the existing SoundPipe and a 48 kHz, two-channel
  SDL callback. Adaptive timing and Direct mode retain their existing meaning.

The mixer is independent of resource selection and decoding. A replacement
receives the same downstream game gain, panning, mixing and timing as the
original PCM it replaces. Source decoders do not acquire another output clock,
mixer thread or device.

## Category volumes: exact scope

This change does **not** expose new Music/Voice/Effects PC sliders. Existing
game volume controls keep their original positions before the shared mix.

The final SPU mixer knows two cores, 48 voices, streamed input and reverb. Those
are hardware/transport identities, not music/voice/effect categories. One core
must not be renamed to “Music”, nor must all ADMA samples be treated as music.
The EE replacement boundary identifies music archive zero and its cue, but the
current CRI/ADMA queue does not carry that identity into the consumed output
span. Voice/effect provenance and shared wet tails are likewise not classified.

Separate native category volumes require carrying verified source ownership
through the real stream mixer **before** contributions become mixed or clipped,
including each owner's gain, pause, stop, loop and reset generation. Scaling
the final mixed PCM cannot recover independent categories. No speculative
channel assignment or unconnected category-mixer API is introduced here.

## Loading and reset invalidate output at the owner boundary

The host previously cleared its output queue when the UI later consumed a
successful quick-load notice. That did not cover direct `load_state` calls,
failed/partial loads or an IOP reset without such a notice.

`set_audio_discontinuity_sink` now connects the timeline owner to the host:

1. The public byte-buffer `load_state` revokes queued output before parsing any
   state bytes. Even an invalid header or a truncated restore cannot leave old
   audio queued while the machine state has changed.
2. SPU state loading and SPU reset invoke the same notification independently,
   so their direct callers also receive the correct lifecycle behavior.
3. The host requests a SoundPipe flush and cancels an already requested host
   notification tone. The device callback discards queued PCM and adaptive
   fade/tempo history before its next block.
4. Saving does not discard sound. Missing state files that are never opened also
   leave the running timeline alone. The callback is not serialized into a save.

The notification makes a nonblocking request. It does not wait on SDL, rewind
source cursors or change restored ADMA/voice/reverb state. Repeated notifications
within one restore are harmless. Sound already handed to the operating system
or physical device cannot be recalled; the boundary governs the next application
callback and its queue.

## Output format and Dolby

The current application output is **PCM16 stereo at 48 kHz**. WAV/FLAC catalog
sources may be PCM16 or PCM24; admitted PCM24 is converted to PCM16 before the
existing game transport. This is not an end-to-end 24-bit path.

The SPU adapter stores SPDIF register values, but its output sink receives
interleaved stereo PCM, not a decoded discrete Dolby bitstream. The source/code
audit establishes that boundary; it cannot establish whether any particular
retail scene contains a Pro Logic matrix signal. No upmix, Dolby decoder,
certification or newly qualified surround mode is claimed. Direct mode avoids
host time stretching; synthetic phase tests do not replace capture and listening
through the intended original decoder.

## Reproducible CPU evidence

`test_native_stereo_mixer.py` runs the active mixer under UBSan against an
independent division-based fixed-point oracle: 100,000 random sequences of up
to 48 inputs, signed per-channel gains, extreme input values, saturation after
cancellation and channel isolation.

`test_audio_timeline.py` compiles the actual SPU implementation, actual SoundPipe,
public load function and public callback forwarding. It checks real streamed
PCM, uninterrupted saves, successful loads, early invalid headers, truncated
loads, reset, callback detachment and fresh playback in both Direct/Adaptive
modes. Existing production SPU input/PCM/reverb tests independently check
sample values, ADMA/IRQ scheduling and wet save-state continuation.

Catalog/replacement/loop tests use small synthetic WAV/FLAC files and their
production provider and loop mapper. They cover sample order, wrapping,
rejection and transactional original-PCM preservation. These checks use no
retail media or physical output device; they do not certify the audible result
throughout the game's campaign.
