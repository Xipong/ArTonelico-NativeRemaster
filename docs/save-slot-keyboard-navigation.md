# Native Save slot keyboard ownership

This checkpoint enables source-owned keyboard navigation for **main-menu Save,
slot-selection phase only**. It does not replace saving, file IO, memory-card
logic, confirmation prompts or Load. No native save writer is called by tests.

## Native evidence and lifetime

- Main-menu ID12 calls `30c4e8`, returning to `2bf33c`.
- The Save wrapper allocates 16 bytes, then calls loop `30c098`, whose frame is
  32 bytes. Observer `30c0f0` authenticates both original saved return addresses,
  the exact source GP-relative singleton and this 48-byte caller chain.
- Slot selection is native mode 3, phase 2 at singleton offsets 63078/63076.
  Offset63090 holds the selected index (0..11); the special-mode bit at63096
  must be clear. Unknown nested native framework frames block this owner.
- `30c314` begins the loop's draw sequence and `30c334` is reached after the
  panel, slot and native dialogue draws complete, before original submission.
  Both seams require the matching loop stack, global pointer and packet owner.
- The source token must receive a successful presented-frame ACK. This keyboard
  lease is independent of coordinate transforms, so widescreen and actual
  aspect fallback retain keys without inventing pointer hit regions.
- `30c34c` retires the loop and `30c578` retires the wrapper. Generation and
  frame tokens prevent old ACKs being reused by another Save invocation.

Progress, errors, overwrite/format prompts, other phases and Load cannot borrow
this permit. Returning to the proven slot phase requires a fresh draw ACK.
The hidden main menu remains blocked while the native Save wrapper is active.

## Focused checks

The coordinator fixture runs exact observer seams and original slot input
`30bd4c..30bfb0`, including its original busy getter and animation setter.
Across 12 indices and both aspect modes, up/down wrap the real slot index;
confirm/cancel return their original results and the pad word stays unchanged.
Sound/preview endpoints remain explicit fixture boundaries; no disk write runs.
Additional cases cover long-held navigation, phase transitions, Load rejection,
focus loss/regain, native loop teardown and presentation-aspect mismatch.

The instrumenter pins the entire retail ELF, affected units and seam words;
composition tests reject drift and duplicate transforms. No game build or
release package is produced. This is not a claim of full Save/Load screen,
mouse, memory-card, overwrite or end-to-end gameplay validation.

The separately authenticated Load sibling is described in
[load-slot-keyboard-navigation.md](load-slot-keyboard-navigation.md). It does
not borrow this Save lifetime or its presentation ACK.
