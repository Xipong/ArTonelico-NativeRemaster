# Passive native-music trace: meaningful bounded capture

This is **observation only**, not native music playback or a cue/PCM contract.
The runtime adapter's public API and structs are unchanged. The header change
only replaces its obsolete first-N comment. No runtime mirror, generated unit,
instrumenter, decoder, playback, renderer, user data or host lifecycle is edited.

## Defect and evidence

The actual v16j candidate archive
`logs/agent-runs/at-native-candidate-qa-67bc4d0db74d45dbb353e08b34bb1595/kept/out/candidate-evidence.zip`,
member `RU-route/native-music-trace.json`, contains 55,184 observations, 53,136
losses and 2,048 retained snapshots. Every retained event is GetStat entry or
return: 1,024 of each. It cannot establish any later cue lifecycle. An isolated
RED run against the original adapter likewise observes 12,025 events but exports
zero Start/Stop entries after 6,000 entry/return poll pairs.

## Capture policy

- Storage remains exactly 2,048 `Event` slots, plus 80 fixed small poll-cache
  states and fixed counters. The observer allocates no heap and performs no I/O.
- **Only** GetStat, GetTime, GetNumSmpl, IsCompleted and GetLpCnt entry/return
  probes are polls. All game play/control/volume producers, StartAfs (including
  post-state), Stop, Pause, SetOutVol and SetLpFlg probes are controls.
- Stable polls coalesce per `(PC/phase, handle)` using the last semantic key and
  result, not a global last-PC or a set of previously seen values. Status changes
  such as `0 → 3 → 5 → 3` remain separate. Cache replacement can add snapshots,
  never merge unrelated streams. Controls invalidate poll baselines.
- Keys include handle/readability and the source handle's status byte `+1`.
  GetTime additionally keys both output-pointer arguments and their read validity.
  Scalar return values for status/completion/loop count are compared exactly.
  CPU budget, ticker and unrelated/clobbered registers are not semantic keys.
- GetTime/GetNumSmpl first baselines are kept; subsequent advancing first-output
  changes with unchanged second output are sampled every 64 changes. Equal values
  coalesce. Backward/wrap edges, second-output changes, status changes and argument
  changes bypass sampling. Raw GetTime outputs are not reinterpreted as PCM or
  wall time. There is no final-tail or final-clock-value guarantee.
- Polls can occupy **at most 512** slots. Controls are never coalesced or sampled.
  At a full 2,048-slot buffer, a control reclaims the oldest retained poll; the
  surviving events stay in increasing observation-ordinal order. When all 2,048
  slots contain controls, further controls are dropped and counted. Reclamation
  has a bounded linear move cost; this opt-in diagnostic is not zero-cost host
  instrumentation, but never changes guest budget, clock, PC, registers or RAM.

## JSON and accounting

Existing `format: at1-adxt-passive-v1`, exact ELF digest and event fields stay
compatible. Additive fields are `retained`, `capture` and `loss`.

`capture` specifies `policy: meaningful-polls-v1`, `poll_capacity: 512`,
`clock_sample_every: 64`, and `poll_state_capacity: 80`.

Each omitted/removed snapshot has exactly one loss reason:

| `loss` field | Meaning |
| --- | --- |
| `poll_coalesced` | Same semantic key and value as that stream's last observation |
| `clock_sampled` | Changed advancing clock payload omitted by the 64-change stride |
| `poll_capacity_dropped` | Poll passed filtering, but poll quota or total capacity was full |
| `control_capacity_dropped` | Full buffer of controls; this control could not be stored |
| `poll_evicted` | A previously stored poll was reclaimed for a control |

`observed == retained + dropped` and `dropped == sum(loss.values())`.
`dropped` thus includes intentional poll suppression, not just buffer overflow.
Ordinal gaps are intentional, not missing producer hooks. Unrecognized PCs and
observations while disabled do not increment counters. Configure clears events,
cache and counters even on an unsupported digest. Disable leaves captured data.

Read safety is preserved: aligned bounded direct RAM reads only, no MMIO, watch
callbacks, compatibility path, scratchpad or wrapped pointers. At wrapper returns,
the original handle is in `s0/r16`, not clobbered `a0/r4`; GetTime output arguments
are in `s1/r17` and `s2/r18`, as inspected in the original AOT wrapper bodies.

Output remains bounded by fixed event count/field widths. A conservative bound is
`2048 * 4096 + 4096` bytes (each event is below 4,096 bytes even with all decimal
fields at type maxima and all five 200-byte raw handles readable). The high-width
real-serializer fixture exports 5,621,064 bytes. No new producer disk writes or
change to the existing opt-in/hash-validation/EE-stop export/no-existing-output
host policy is introduced. Host file refusal/lifecycle are inherited, not retested
by this CPU fixture.

## Verification

```sh
W=/home/xipong/agent-work-main
P=$W/projects/ArTonelicoNative
$W/scripts/agent-storage run --task at1-music-trace-final \
  --keep out/evidence.json --keep out/captures.zip -- \
  $W/scripts/agent-python $P/tests/native_music_trace_acceptance.py
```

`tests/native_music_trace.cpp` drives the **actual production** `observe()` and
`write_trace_json()` with controlled CPU/RAM hook states. The Python consumer
parses that exact serialized output, not a reimplementation or a mock of capture.
All nine modes pass with clang and GCC UBSan (18 cases); JSON bytes match between
compilers and all bound source hashes are unchanged during acceptance.

- Flood: 6,000 repeated GetStat pairs **before** Start; all subsequent cue 17/18,
  Stop, pause/unpause, volume 128/256, loop and game producer events remain visible.
  12,025 observations → 27 retained, 11,998 coalesced, **zero capacity/control loss**.
- Variants: distinct/revisited statuses, handles, GetTime pointers and outputs,
  completion and loop-count transitions survive; return a0 is deliberately invalid.
- Clock: 6,000 advancing GetTime and GetNumSmpl pairs verify exact stride and loss
  counts; rewind, second-output, status and pointer changes remain visible.
- Poll pressure: 3,000 distinct polls retain 512, count 2,488 quota drops, and still
  retain subsequent Start/post-state/return and Stop entry/return.
- Reclamation: 512 polls + 2,049 controls retain all first 2,048 controls; exactly
  512 poll evictions and one control-capacity drop. A later poll drop is separate.
- Invalid/null/unaligned/end-of-RAM/wrapped pointers, unknown PC, disabled capture,
  reset/reconfigure and high-width/full-capacity JSON are covered.
- Every observer invocation preserves the entire CPU byte image; final comparison
  covers all guest RAM against the fixture-authored expected bytes.

Final evidence:
`logs/agent-runs/at1-music-trace-final-b504f7f34c2e4c3096b7860c5f3976a3/kept/out/`.
Original-defect RED evidence:
`logs/agent-runs/at1-music-trace-red-bafcbf0698f64e3686becd1675290615/kept/out/evidence.json`.

## Real limits / integration handoff

Distinct status/argument transitions bypass coalescing/sampling, **not finite
capacity**: after the 512-poll quota they can be lost, with explicit counters.
Entry/return snapshots are not atomic call pairs; near exhaustion one phase can
be lost. This is a bounded prioritized history, not a complete campaign log.
Only fixed known hook PCs are observed. Cache eviction and control resets can
produce additional baselines. Poll suppression intentionally omits raw-handle,
ticker and unrelated-register changes that are outside its semantic key.

No full runtime build, game, generated-tree copy, AOT execution, PCM generation,
audio sink, guest mute or device run was performed. Controlled hook states prove
the capture→JSON contract, not live campaign cue coverage or guest instruction
execution. Decoder/guest PCM parity, consumed sample clock, fades and native
playback remain unknown. Parent owns staging exact changed sources, rebinding the
instrumentation/source receipts, the one shared build and eventual opt-in game
observation. Existing V16j binaries are unchanged and still contain the old trace.
