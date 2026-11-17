# Source-bound Install browsing keyboard

This checkpoint covers the original main-menu Install entry (ID 15), its root
and three recursively entered browsing/selection phases. It does not authorize
the separate targeted entry or the installation confirmation phase.

## Pinned ownership

Entry 312400 must return to main 2bf468 and create the original 171248-byte
stack object. Stage registration completion 31246c authenticates self/draw and
saved caller; exit 312480 ends the lifetime. The alternative 312498 entry has
a different frame and starts phase 5 with flag 512 at object+171224; both the
entry identity and flag prevent it from borrowing the main-menu lease.

The typed descriptor pins all six original stage pairs and lifecycle callbacks
310754/3109f8/310a70/310a8c. Admission is narrower: root framework stack O,
caller 312478, initial stage 0; then only the exact chain 0→1→2→3. Child callers
are 311170/3114ec/3118a8. Stack deltas are 80/96/96 bytes, reflecting the actual
48-byte framework and 32/48/48-byte parent callbacks. Saved parent return 13cd18
is checked at offsets 16/32/32, and each saved child return at childSP-16 must
match its source caller. The current stage equals the last captured initial
stage; alternate recursion, phase 4/5, unknown stages and flag drift fail closed.

Draw 310a8c through 310bb0 checks object r17, the exact source stack/return and
immutable phase identity. Keyboard admission requires a successful presentation
ACK, including after nested returns or focus changes. Aspect fallback preserves
coordinate-free keys, never pointer geometry.

## Native consumers exercised

The combined fixture executes original popup 2bec40, song/list wrapper 31bfc4,
recipe-list wrapper 31add8, dual slot selector 31cd18 plus hide 31d24c, and
numeric selector/cache writer 32b938. Inputs and outputs are real generated
statements, with no mocked selector result or pad rewrite. It exercises both
aspect modes, the exact four-frame owner chain, mode/phase/return rejection,
focus and teardown alongside every existing owner.

This is not a full Install playthrough. The surrounding preview/game-data
handlers, actual installation and confirmation phase are not executed or
claimed complete. No mouse geometry or high-resolution screen acceptance is
claimed by this keyboard-only checkpoint.
