# Real ADX source through the original scheduler and native mixer

This optional private-input proof replaces the authored decoded PCM in the
completed-job publication fixture with actual original ADX execution. It selects
a real `STREAM.AFS` member with nonzero initial predictor history, reads its first
64 stereo ADX blocks privately, and decodes eight consecutive 256-frame jobs.
The current verified disc selects member 0.

The original 16-slot scheduler executes a job in slot 15, including its armed to
working to completed transitions. Original stereo ADX code writes directly into
spans leased from the original per-channel circular queues. Predictor history is
carried across jobs. Coefficients come from the separately pinned original
coefficient-builder/cosine path for the actual 500 Hz / 48 kHz source profile;
source total frames are retained rather than replaced with the test prefix size.

Each decoded sample is compared with an independent integer ADX oracle using
actual header seeds, block scales, clipping and signed-floor prediction. Original
full publication then commits those decoded spans and releases the completed job.
The original producer, local descriptor queues, slot-0 bridge, slot-1 controls,
actual native IRX ACKs and mixer follow the already qualified path. The complete
2048-frame expected mixer window must match, with zero-only samples outside it.
This includes genuine leading/internal musical silence: anchoring only on the
first nonzero output would incorrectly discard real frames that quantize to zero.
The match does not measure onset latency or independently time leading silence.

Three negative runs are required: zeroing real initial history fails raw decoded
PCM comparison; omitting publication fails frame accounting; dropping transport
DMA fails the ACK check. No original media or generated code is committed. Disc
prefix, expected PCM, extracted original source and IRX are temporary private
inputs. There is no game build or released audio file.

Run `test_music_real_output.py` with `AT1_GENERATED`, `AT1_ELF`, `AT1_MODULES_FP`
and `AT1_DISC_PAK`. The main native IRX integration harness uses UBSan. The existing
coefficient helper uses ASan/UBSan; in traced environments use
`ASAN_OPTIONS=detect_leaks=0` because LeakSanitizer cannot inspect a ptraced process.

## Remaining qualification boundary

The fixture explicitly arranges the job slot, publication-owner state and source
leases, loading real source bytes and header history. It does not prove the full
AFS read/start caller or automatic live scheduling. Completed-job status comes
from the actual scheduler, while its parent decoder-owner bookkeeping is still
prepared by the harness. Setup RPCs, cache/serialized lock adapters, DMA copy and
completion-status adapters and separately invoked transport pumps remain explicit.
This is not hardware SIF timing, device/listening validation, complete-track/loop
qualification, save-state qualification, or an HD-pack takeover. Production
replacement code, original fallback, shared ownership and loop defaults are
unchanged.

## Picking a live cue to qualify

Use the installed player's existing opt-in passive trace (see
[trace scope](NATIVE_MUSIC_PASSIVE_TRACE.md)) to capture from before the cue starts.
For a chosen AFS archive/member, record start, running playback, pause, resume,
running playback again, and stop. Use the actual AFS archive ID for the capture:

```sh
python tools/summarize_music_trace.py trace.json --qualify-cue ARCHIVE MEMBER
```

A passing report needs exactly one observed occurrence of the chosen cue, no
overlapping observed cue, no capture capacity loss, an observed Stop return,
and valid game-time and shared ADMA counters before pause and advancing after
resume. Exit 1 means the observations are insufficient; the report gives the
reason. This intentionally does not reject a trace for ordinary poll coalescing
or stride sampling. An already active cue whose start was outside the recording
cannot be excluded by this check, so record from a known quiet baseline.

This narrows a candidate for a subsequent real ownership test. It does not
attribute mixed audio to the cue, prove transport ACK for pause/resume,
establish same-clock output, or permit replacing the game's active producer.

### Attribute original PCM without a music pack

The optional original-cue witness reuses the existing source-bound ADX hook
but runs against the **original loaded game cue** with no pack. It only observes
the requested archive-0 member. Successful StartAfs and a verified header
establish the handle → transport → decoder → job chain. Only a completed job
that passes the original ownership, cursor, stereo, ring, and alias checks
contributes frame counts. The witness neither writes guest RAM nor provides
samples, adjusts the guest clock, opens another player, or changes the
original PCM publication. It exports counts, not PCM. An unrelated cue does
not contribute; handle reuse or an aliased owner revokes the binding.

For a clean run, expect exactly one observed start, header, and Stop;
at least one accepted block and one nonzero frame; and no rejection or
invalidation. The witness's Stop is the original call **entry**, so compare
with the passive trace above to see the return and the pause/resume calls.
Stop, owner reuse, reset and attempted state load cannot carry an old binding
into another generation. A zero-block result or failed witness is a negative
observation for that run, not proof that the member's PCM is absent. The
fixture exercises this read-only path with authored RAM; exact game trace,
control acknowledgement, DMA publication and device ownership remain to be
qualified in the installed player. The original game producer is not disabled.

From the Windows PLAYER with the original soundtrack selected, run
`ArTonelico.exe --qa-original-music-cue MEMBER` using a fresh, isolated
`--user-data` directory. Choose the member for the intended scene, let it
advance, pause/resume in-game and stop it before closing. The normal launcher
log ends with `[at1-music-cue]` counters; the same run exports
`diagnostics/native-music-trace.json` under userdata. Use the existing
`--qualify-cue 0 MEMBER` option on that file. The PCM witness and shared
transport trace are complementary: both must pass before making further
ownership claims. Diagnostic mode does not silence or reroute original audio.
