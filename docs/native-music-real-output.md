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

### Isolated original queue → native Session handoff

The same private runner exercises a second route using the same decoded
input in both paths. In that route the original EE job completion fills the original
circular queues, then both ready spans are acquired with the original queue
operation. The fixture transfers 2048 interleaved frames to a single
`native_cri::Session`, and retires both original spans only after the Session
accepts the stereo source. It never starts the original IOP host, slot-0 bridge,
or PCM worker in this route. The alternative reference run still uses those
paths, in a separate process.

The test waits for genuine Session acknowledgments, checks the complete
uninterrupted PCM window against the independent signed-floor mixer oracle,
and requires a channel-swap mutation to fail. It also checks pause/resume
without changing the queued PCM, gain ACK while paused, stop serialized behind
a pending control, and a reset/reopen with stale source and control leases
rejected. Only the uninterrupted runs assert exact silent-frame placement;
the paused run verifies the ordered audible pairs across the inserted silence.
No original media or generated module is added to the repository.

This is an isolated PCM ownership transfer after original EE publication,
not a live device handoff, automatic AFS admission or game save-state restore.
Pause/gain/stop are the real CRI commands issued by the Session; the fixture
does not connect those commands to the game's live controller. The public
compile and ready-queue transfer checks need no retail inputs. The ready-queue
check covers exact interleave, size/address/alias refusal, stale owner epoch,
and both source spans retained when the receiving side refuses.

With `AT1_GENERATED`, `AT1_ELF` and `AT1_MODULES_FP`, the runner executes both
routes plus mutations using deterministic authored ADX blocks with distinct
stereo signals and nonzero histories. This uses original code and the actual
native IRX, not the retail soundtrack. The separate retail-disc case still
requires `AT1_DISC_PAK` and chooses an asymmetric stereo prefix from the disc.

### Require the native ADX producer for one cue

`ArTonelico.exe --qa-require-native-adx MEMBER` (archive 0, original
soundtrack) binds one fresh cue to its authenticated job. This differs from the
read-only cue witness: the selected stereo decoder must use either the full
native block or native sample pairs at real scheduling boundaries. Its original
scalar sample recurrence is not permitted. The job is identified through the
original caller's seed-pointer slot (decoder stack +112 → job +52), not from
an output buffer that another cue could reuse. Before publication, every
decoded frame in that job must be accounted for through a native kernel.

An unsupported selected job fails with a visible runtime error; a run that
never observes a completed selected job does not qualify either. The mode does
not change stereo PCM or manufacture silence, fake acknowledgments, or
start a second player. Original marker handling, preemption, publication,
game-facing control and mix timing continue to run. Other cues retain their
normal behavior. Load/reset clears the binding; already active cues restored
without a fresh witnessed start are outside this diagnostic's scope.

The exact generated scheduler differential covers native full blocks and
partial low-budget native-pair execution, identical CPU/RAM against original
execution, and PCM admission at completion. Asset-free tests verify unrelated
jobs remain untouched on refusal and an unsupported selected job cannot
fall back. These are producer tests, not Windows game playback or replacement
of the game's CRI/ADMA/SPU transport. The separate isolated Session experiment
above does not run in the installed player yet.

### Two cues, one native CRI host

The private fixture also runs two cue handles in a **single** actual CRI IRX
host, two queue types, one clock and one mixer. The stock stereo peer's decoded
PCM goes through original EE queue publication, PCM DMA worker and slot-0
descriptor bridge. The authored probe cue uses a distinct circular queue,
configured left-only so the stock right channel can be compared exactly from
the shared stereo output. Both binds use real IRX handles.

A shared slot-1 packet starts both handles. Subsequent targeted pause, resume
and stop use the original native opcodes and real ACKs. While the selected
queue is paused, the stock peer continues to consume its descriptors and every
right-channel sample remains identical to the stock reference. After drain,
resume produces the selected cue only on the left. Retiring the selected handle
does not revoke the original peer handle or its ability to reclaim both exact
original free spans. A wrong-target pause must fail the selected queue's
no-advance check.

This test packs known slot-1 control entries directly into the owned test
transport (rather than running the game's mixed two-handle control producer);
the IRX supplies the ACKs. It proves isolation within one host, not live mapping
of game handles, native-to-game status ownership, Windows device latency or
save-state handoff. Production remains unchanged. The same input requirements
as the exact-EE/IRX test above apply; the authored case does not require a disc.
