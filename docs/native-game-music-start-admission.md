# Original StartAfs admission is not transport handoff

The pinned inner `StartAfs` path (`0x3aa3c8`) first handles a null handle error.
For a non-null handle it calls original Stop, then asks `0x39db88` to resolve the
archive/member using the handle's working buffer at +176. Any nonzero lookup
result returns without publishing new admission fields. A zero lookup result is
not sufficient: when handle +8 is null, the original error path writes status byte
+1 = 6 and error halfword +96 = -1, without taking the success path.

Only the admitted branch copies the three resolver outputs into +184/+188/+192,
copies +176 to +180, and sets bytes +1/+2/+172 to 1. The next call, `0x3a9c18`,
is not an I/O start or SIF ownership transfer. Its original wrapper enters/leaves
the lock and its inner setter writes the byte at handle +152. If handle +4 points
to a child, original `0x3a2288` writes the corresponding child word +156. This
StartAfs path passes zero to that setter. No units are inferred for resolver fields.

The authored test executes the three hash-pinned original slices with 60 cases:
null handle, negative and positive lookup failures, missing +8, successful admission;
each with/without a child and multiple archive/member selectors. Resolver, original
Stop, lock and diagnostic callbacks are explicit supplied boundaries. The original
admission code and downstream flag setter execute; exact handle/child modifications,
callback counts/order prerequisites, stack and callee register restoration are checked.
Suppressing the lookup-failure branch must fail. The test uses private verified ELF
and generated source, extracted only into temporary files; none are committed.

This does not execute AFS resolution, original Stop, SIF transfer, the kernel or a
live audio device. The flags and successful return cannot authorize a parallel
LosslessStream or removal of original transport. That still requires proof of the
subsequent producer/IOP ownership and reset/save-load behavior. The existing explicit
control adapter remains caller-owned; no automatic start hook or SIF takeover is
installed here. Original fallback and default-off game loops are unchanged.

Run `test_music_start_admission.py` with `AT1_GENERATED` and `AT1_ELF`. In a ptrace
sandbox use `ASAN_OPTIONS=detect_leaks=0`; ASan/UBSan still check the small fixture.
