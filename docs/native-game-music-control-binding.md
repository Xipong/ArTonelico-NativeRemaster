# Explicit game-control link to an owned lossless producer

`GameMusicControl` connects stop/pause/resume events to an **already owned and
started** `LosslessStream`. It never starts a cue, registers SIF, observes guest
memory, silences the original mix, or changes a clock. A caller must first prove
its transport handoff and supply the exact original game handle and a nonzero
lifecycle epoch. This API does not make that ownership proof on the caller's behalf.

Binding checks archive/member against a read-only active producer identity and
captures its session source token and catalog revision. Every matching event
rechecks that identity. Reset, external stop, catalog replacement or producer
reuse therefore cannot redirect an old binding to a new cue. Mismatched handles
and epochs do nothing. A binding cannot silently be overwritten; detach is explicit
and does not stop a source.

The separately qualified original game selector resolves archive/member and its
wildcard into concrete handles. Feed those concrete stop/pause/resume boundaries,
not a Music Hall row or guessed global command, to this adapter. The original
pause argument 1 maps to `Pause`, 0 to `Resume`. No original selector hook is
installed by this checkpoint.

`Applied` means the owned producer accepted the operation, not instantaneous
silence at the device. `Retry` retains the binding when start/control ACK blocks a
pause or resume. The serialized caller must retain that event and preserve order;
the adapter does not buffer, reorder, discard or advance game commands. `LostSource`
revokes the binding without touching a replacement cue. `Stop` detaches the control
link after requesting the owned stream's normal asynchronous stop. Later events
cannot cancel that stop. Invalid controls or nonmatching identities return
`NotMatched` without dispatch.

The actual private-IRX whole-file fixture exercises this link for finite and looping
authored tracks, including pause, pending volume ACK, retry/resume and stop. It checks
wrong handle/epoch/key, zero identity, rebinding refusal, and a stale binding after
producer reuse; no native command may be sent to the replacement source. Existing
exact PCM/tail/loop and external-stop regressions remain. Source game selectors and
native producer control are qualified separately; the test supplies their association.
It is **not** execution of a live AFS/SIF-to-IOP handoff or parallel game playback.
No original media or generated module is committed; default-off loops and original
fallback remain unchanged.
