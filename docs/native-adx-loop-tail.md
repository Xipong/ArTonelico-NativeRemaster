# Preserve exact post-loop tails without rejecting aligned loops

This documents the earlier aligned-end baseline. Subsequent guarded partial-end
support is described in `native-adx-partial-loop-end.md`; live qualification is
still absent.

The experimental mapper previously required the *full source frame count* to be
a multiple of 32, even when the original loop never reaches its post-loop tail.
The real source has 13 additional tracks with aligned loop endpoints but a
partial-block full length. Only that redundant total-length alignment guard is
removed. Begin/end must still be block aligned, compressed byte offsets must
agree exactly, total length remains exact, and source/header/identity/sequence
mismatches still reject. Nothing rounds a length or publishes a padded tail.

The optional real-disc regression uses member 32: 2,969,608 source frames,
loop [389,792, 2,949,792), leaving 19,816 post-loop frames. The final ADX block has
only eight visible frames. Against the unchanged source the test fails admission;
with the narrowed guard it passes:

- All 92,801 decoded blocks, including the padded final block, match the pinned
  original decoder's full CPU state and final RAM. A temporary reference WAV
  retains precisely 2,969,608 visible frames, never the final padding.
- Exact real header and parsed metadata bind to archive/member 0:32. Production
  replacement runs through original completion/publication, intro/repeat and
  original history helper chain for the intro plus four loop bodies.
- Sample equality and final full CPU/RAM equality show that neither the original
  reference nor replacement publishes the post-loop tail during those repeats.
- Wrong identity, loop points, raw/parsed fields, initial/mid-intro compressed
  cursor drift, rounded-away pack tail, and raw/parsed total disagreement reject.
  Original PCM and source accounting remain the fallback. Default-off is tested.

The source-index authoring tool and native pack checker now use endpoint
alignment, not full-file alignment. This makes 32 source tracks geometrically
eligible instead of 19, not 32 live-qualified HD replacements. Exact replacement
length, loop points and source matching are still required.

These are offline source-bound fixtures with supplied decoded-job/queue inputs;
real histories are fed from original decoded PCM and captured/restored by the
original helpers. Live scheduler/device/listening qualification is still absent.
Experimental game loops remain opt-in/default off. No original music, headers,
executable bytes or generated code are committed, and no game build is run.

Late fallback limitation: this differential uses an exactly phase-matched original
PCM reference. If an unrelated HD edit fails after a replaced prefix, returning
to original PCM may still produce an audible discontinuity. Fail-closed behavior
does not promise a seamless transition between different recordings; no guessed
crossfade, clock adjustment or replacement-after-rejection is introduced.
