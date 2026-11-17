# Local loop evidence capture (opt-in, no audio export)

This read-only diagnostic records the real music loop state machine. It does
**not** enable loop replacement, attach another player, change music timing,
send network requests or record PCM/ADX bytes. Capture only runs when explicitly
enabled. The disabled hook is an inline guard: no RAM snapshots, hashing,
allocation or file I/O. Configuration and export run with EE execution stopped.

## Windows procedure

Use a build containing the v7 audio instrumentation (37 hooks). In PowerShell,
from the folder containing the launcher:

```powershell
$env:AT1_NATIVE_MUSIC_LOOP_CAPTURE = '1'
.\ArTonelicoLauncher.exe
Remove-Item Env:AT1_NATIVE_MUSIC_LOOP_CAPTURE
```

1. Start a music cue normally, preferably from a cold launch. A track already
   active inside a loaded state is not adopted by guessing its ownership.
2. Let its intro and at least one complete repeat play. If possible, then switch
   tracks or stop the cue through normal gameplay. Note which scene/track you
   heard and whether there was an audible gap. Do not assume an album edit has
   the same intro or loop coordinates as the original.
3. Quit normally. Do not kill the process: the metadata is exported on shutdown.
4. Find `diagnostics/native-music-loop.json` inside the selected user-data
   directory (by default the launcher's `user-data` directory). The runner log
   states whether export succeeded. This JSON is the evidence file to share;
   no soundtrack, ISO, AFS, WAV or game binary is required.
5. Move/rename the previous JSON before another capture. An existing file or
   symlink is refused; final export uses exclusive creation and never overwrites.
   A failed write may leave a partial diagnostic file, explicitly reported as an
   export failure. Remove the environment variable to return to normal operation.

The launcher preserves this `AT1_` environment variable. The diagnostic is
independent of passive music tracing and of `--music-pack`. Current game loop
tracks already use the original audio fallback; this feature does not admit new
replacement formats or loop contracts.

## Bounded contents and interpretation

Only archive 0 music owners observed through actual StartAfs are admitted, with
at most four simultaneous owners. The record contains guest object addresses,
archive/member IDs, scalar counters/flags/format and loop coordinates, plus
64-bit hashes of normalized predictor-history fields. It does not contain PCM,
encoded music, header dumps, native process pointers or host file paths.

There are 128 reserved control/header/boundary/discontinuity records and 128
rolling recent PCM-completion/publication **metadata** records. Thus a long intro
cannot evict its header or loop-boundary witnesses merely by decoding blocks.
`observed`, `dropped` and `evicted_samples` are explicit; missing records are not
filled in. Export is ordered by `sequence`. Reason codes and scalar field offsets
are included in the JSON. Hashes are diagnostic comparisons, not audio quality
measurements or assertions that two soundtracks match.

Reset or attempted state load clears ownership and retains a timeline
`discontinuity` record. A new StartAfs witness is then required. Stop, ownership
drift and untracked source changes invalidate the owner. No arbitrary RAM scan
or mid-track adoption is performed.

Qualification must correlate header, intro transition, publication, predictor
restore and loop-count increment. In particular, D136 is cumulative while T64
resets at segment boundaries; a raw modulo would be wrong. The after-increment
label can also be reached with looping disabled, so it is not proof of a wrap
without the corresponding post-history-restore witness. This capture provides
evidence for a future checked loop implementation, not a full playback claim.

## Offline witness check

With Python installed, run this read-only tool from the source checkout:

```powershell
python tools/verify_music_loop_capture.py 'C:\Port\user-data\diagnostics\native-music-loop.json'
```

It prints a bounded JSON report and does not modify the input or enable anything.
`consistent_witness` means retained scalar records fit the narrow aligned-loop
contract: a complete intro snapshot, two history-restored wraps with exact count
increments and matching decoded/publication frame cadence. It is **not** a live
capture authenticity check, listening test or proof of full playback correctness.
`insufficient` requests missing evidence; `inconsistent` identifies a mismatch
with this narrow contract, not necessarily a defect in the original game.

Header records also contain length, version and an opaque hash, never header
bytes. Metadata immediately around boundaries is promoted to the reserved pool
(reason 5), so subsequent normal decoding cannot erase those timing witnesses.
A report with reserved-record losses, missing header metadata, a state-load
boundary, sub-block endpoints or unpaired loop exits is not treated as complete.
The exported `replacement_enabled` and `playback_qualified` fields remain false.

## Runtime shadow mapper (not a replacement gate)

While capture is enabled, each observed music owner also runs a bounded scalar
`LoopMapper`. It emits `shadow_mapping` per snapshot: state, candidate original
source frame and frame count. `replacement_allowed` is always false. State 6 is
sticky rejection until a fresh owner/header generation. Reset/load/stop discard
that owner's mapper; a new header alone cannot revive a rejected generation.

The admitted diagnostic subset requires normal stereo 48-kHz ADX, 32-frame-aligned
loop endpoints and matching encoded-byte coordinates. Pre-completion candidates
use actual `T52`, never cumulative-counter modulo. Every candidate must be paired
with exact original publication increments in `T44/T48/T52/T64/T68` and `D136`.
Intro snapshot, repeat restoration and loop-count increment must occur in order;
missing publication, foreign callback, seek/counter drift, ownership change,
unsupported loop-off branch or counter wrap rejects the mapping. This deliberately
rejects unqualified batching/cadences rather than guessing.

The actual-AOT fixture now runs this mapper alongside the pinned original intro
and repeat callbacks (54 configurations, three repeats), including mode-specific
loop-off behavior. Separate tests cover 64 wraps and sticky reset/seek/identity/
missing-publication failures. These are source-contract tests, not a live capture
or an audio listening test. The original transport and looped PCM remain unchanged.
