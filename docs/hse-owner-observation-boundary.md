# Read-only source owner observation boundary

DMA no longer reads owner draw/receipt/ledger fields directly. The observation
adapter returns a value-only admitted-draw snapshot, checks the current ledger,
and copies a retained receipt without consuming it. Missing receipts leave the
output unchanged. The existing owner `take` remains the consuming transition.

An observation does not call validation, authorize execution, pin an allocation
or extend a generation lifetime. A copied ticket can become stale immediately
after a reset. This is a single-producer source boundary, not a cross-thread
snapshot mechanism or a complete PC-native actor/session API.

DMA keeps its enabled/valid/current-ownership order and all cancellation points.
Draw field copies are side-effect-free and do not read guest memory. Receipt
copying still occurs only after the append/flush guards, before confirmation.
Borrowed packet RAM and pinned source validation remain in the source adapter;
neither is presented as native scene or resource ownership.

Portable regressions check immutable copies, stale generation refusal,
non-consuming receipt access and unchanged output on absence. The existing
actual-source DMA regression checks lifecycle, submission refusal, late flushes
and complete emitted GIF parity. No new feature, configuration flag, mutation
hook or live presentation path is added.
