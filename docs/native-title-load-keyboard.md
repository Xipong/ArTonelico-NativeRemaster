# Source-bound title-screen Load keyboard

Load from the title screen has its own authenticated origin. It does not borrow
an in-game main-menu lease, and an arbitrary caller of the common Load wrapper
cannot acquire navigation. The existing Save/Load slot bridge and presentation
mailbox are reused; origin identity is separate and immutable.

## Source chain

The title wrapper 2D3DB0 creates a 2464-byte stack object and is called at
14377C. Its original framework begins at 2D3E60 with stage 0. The four lifecycle
callbacks and four stage pairs are checked exactly. Load is reached only in
stage 3 (callback 2D3BEC), selected native action 1, with object+2412 also 1.

The framework contributes 48 stack bytes and the title callback another 32,
so Load entry SP+80 must equal the title object/frame. Saved caller witnesses
are object+2448=14377C, object-16=2D3E60 and entrySP+16=13CD18. The common Load
entry must return to 2D3CA4, not the in-game caller 2BF34C. Its existing 32-byte
wrapper, 32-byte common loop, singleton, mode 2, phase 2, slot bounds and busy
checks remain mandatory. Exactly one captured title framework is allowed;
unknown nested frameworks revoke navigation.

The captured framework generation is rechecked for every binding. Title
origin, mode and phase are included in draw/ACK identity. Repaired fields,
modal return, focus return and a newly opened Load screen require a new valid
presentation. No mouse hit map or unsupported Load prompt is inferred.

## Validation and limits

The combined native fixture covers both aspect modes; all twelve slots with
original Up/Down/confirm/cancel result handling; wrong entry and outer callers;
mutated descriptors, phase and action; nested framework suppression; focus;
and loop/wrapper/framework teardown. Confirm is observed only as the native
slot consumer result. The actual save-file loader and title transition are not
executed, and no save data is changed. All prior in-game Save/Load, overwrite,
Shop, Items and other owner fixtures remain in the same test runner.

Read-only checks against the supplied private AT1PAK01 disc recovered the
9974324-byte retail executable with the pinned SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
CRC checks passed for every block read. No executable, disc bytes or game
assets are included in this repository. This is source/native-consumer proof,
not a visual title-screen playthrough or complete PC-remaster acceptance.
