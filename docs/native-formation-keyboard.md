# Source-bound Formation keyboard

Formation (main-menu ID 7, original title 隊列) has a keyboard-only owner. It uses
native input, remapping, held-key and focus policy, without inventing mouse
geometry or rewriting pad state. The presented native draw must be acknowledged;
a requested widescreen projection falling back to 4:3 does not revoke source
keyboard ownership. Failed presentation, focus loss and lifecycle changes do.

## Exact source boundary

Pinned unit0072 and ELF words authenticate entry 2c8aa0 from main return 2bf3e4,
89984-byte stack object, ctor completion 2c8b00, and destructor exit 2c8b74.
The lifecycle table is 2c81e4/2c82b0/0/2c82d8. All four initialize/update pairs
are checked by the typed descriptor, not only the currently selected stage.
Draw 2c82d8 through 2c8380 requires callback return 13cd50, the actual framework
stack, matching object and immutable stage identity at both ends.

The root framework is object/stack O, caller 2c8b6c, initial stage 0. Only its
three exact recursive children are admitted: stage 1/2/3 at stack O-96, callers
2c85e0/2c8610/2c8638, saved parent callback return at childSP+40 = 13cd18 and
saved framework return at childSP-16 equal to that caller. A different caller,
stack, stage, unsupported depth, callback table or owner cannot borrow this
lease. Entry and return require fresh presentation acknowledgement.

## Focused validation and limits

The combined owner fixture executes source hooks plus original CPU input paths:
root selector seam 2c939c -> 11e830; party widget 2c9d8c -> 11e830;
support widget 2ca540 -> 11e830; list wrapper 31bfc4 -> 142294 -> 11e830.
Neutral, confirm and cancel results are produced by those original functions,
including the selector's neutral return 5, not mocked. Both wide and 4:3 modes
exercise root/child ACK, forged caller, phase/return mutation, callback drift,
focus loss/regain, failed present and teardown. Existing owners remain in the
same regression fixture.

This is not a complete Formation playthrough. It does not execute party swaps,
preview/game-data loading, validate the visual screen, or enable pointer support.
The root test begins at its exact selector call seam, not the entire visual
update function. No full game build is required by this checkpoint.
