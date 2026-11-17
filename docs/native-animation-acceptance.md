# Private retail animation timing fixture

`tests/test_native_animation_timing.py` is opt-in. Set `AT1_ELF` to the
supported JP SLPS_256.04, `AT1_SYSTEM_MENU_GENERATED` to its original generated
AOT directory, and `AT1_ANIMATION_PAK` to a privately owned disc.at1pak.
Run with pytest and g++. No game files, generated AOT bodies, screenshots or
save data belong in the repository. Without all inputs the test skips.

The fixture validates the resource profile's exact ELF, embedded boot ELF,
logical disc identity, block CRCs read by PakReader, and B01 pack digest.
It follows the ELF FP descriptors to extract 18 bounded HSE members into the
temporary test directory, then executes digest-pinned original parser, reset
and forward-update statements. Allocation/file/memcpy boundaries are isolated;
frame/duration arithmetic is not replaced. Every source tick is checked
against the HSE command durations, including final-frame clamp and freeze.
Observed sequences contain 2–61 frames and 26–200 source ticks.

A controlled event driver also runs each real sequence at presentation caps
30/60/75/120/144/165/240. It invokes the actual presentation Boundary and checks
that presentation alone cannot alter the actor frame/timer. Every source tick
and final duration remains identical. The driver's source cadence is 60 Hz,
matching runtime `system.cpp::frame_cycles` NTSC policy; PAL is 50 Hz there.
This is a deterministic separation/consumer regression, NOT evidence that the
live viewer executes one animation update per VBlank, not a GPU capture, and
not measured wall-clock pacing or interpolation acceptance. It does not enable
any experimental runtime path or change simulation speed.

The unused JP viewer entry is 0x129260; the original Help call at 0x2BF3FC is
0x0C0B349A, not the viewer patch. Viewer subject/animation indices are stack
locals SP+2576/+2580 after its 2688-byte allocation, not universal globals.
The published TCRF absolute addresses only match a particular entry stack.
No live patch or user save is modified by this fixture. Next acceptance gate
is an isolated viewer trace establishing its wait/update relationship, followed
by real presentation/resource ownership checks; these are not claimed here.

## Original viewer wait boundary

`test_native_viewer_wait.py` separately executes pinned original `106aa8..106b50`
wait-accounting statements and `343570..343600` polling statements. The viewer
calls `106b50 -> 106a0c`; this computes `ceil(timer0 / 262)`, pads to display
state `+72` through sync calls, records accounted fields, and requests one final
sync when `+72` is nonzero. It does not justify blindly multiplying animation
updates by the desktop refresh rate. The test covers target values 0–3 and
seven elapsed timer values around the 262 boundary.

The normal GS-sync route (`106c68 -> 33dc68 -> 343570`) clears INTC status bit 2,
waits for it, then clears it again. Runtime `hw.cpp::vblank_start` raises interrupt
2. The source polling test checks that a missing event suspends at `3435b0`,
then only a supplied event allows return with the stack restored. Interrupt
control and MMIO are explicit fixture boundaries, not actual host scheduling.
The movie-active alternative through `3a02f8` and the full viewer loop remain
outside this fixture. Presentation cannot replace these source synchronization
conditions; this checkpoint adds no live interpolation or timing modification.

## Owned same-cel packet experiment

`test_native_animation_packets.py` adds one deliberately narrow experiment:
B01_01INI cel 0, original `126328..126f18` draw statements, 13 original 112-byte
sprite packets. It validates subject0 slots 2662–2666 at ELF VA `574c88` against
the corresponding image-name rows before using those IDs. File/texture state
services are explicit boundaries; rotation and packet flush are refused.

Two isolated original draws at X=320 and X=322 produce owned packet copies.
The research-only midpoint accepts identical non-XY bytes and bounded XY
changes. Its output equals, byte for byte, a third original draw at X=321.
The test checks that original cel/timer remain zero, clearing scratch RAM does
not alter the owned result, and changed UV/state/count/teleport is refused
without replacing the last result. This demonstrates a same-cel translation
case, not a generally safe interpolator. Its helper is local to the test,
not called by production. Cel identity, actor generation, camera continuity,
texture residency and frame ACK ownership still need separate live proofs.

A private CPU visual probe assembled this cel from the real TIM atlases. These
assets are indexed TIM (magic 0x10, flags 9), not TIM2. The diagnostic used a
provisional RGB555/transparency interpretation: upload alpha/STP semantics are
not verified, and it is not a GPU screenshot or exact visual acceptance.
No image, palette, HSE, packet capture or original instruction body is published.
