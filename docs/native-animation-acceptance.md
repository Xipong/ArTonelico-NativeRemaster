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
case, not a generally safe interpolator. The initial witness used a test-local helper; the reusable helper below also
remains unconnected to production presentation. Cel identity, actor generation, camera continuity,
texture residency and frame ACK ownership still need separate live proofs.

A private CPU visual probe assembled this cel from the real TIM atlases. These
assets are indexed TIM (magic 0x10, flags 9), not TIM2. The diagnostic used a
provisional RGB555/transparency interpretation: upload alpha/STP semantics are
not verified, and it is not a GPU screenshot or exact visual acceptance.
No image, palette, HSE, packet capture or original instruction body is published.

## Reusable experimental owned pair (not enabled in game)

`native/at1_owned_hse_translation.hpp` promotes the arithmetic to a bounded,
standalone source-time sampler. It accepts only the witnessed source producer,
subject/animation/cel 0 and 13 original sprite records, including exact GIF
layout tags. It owns at most two 1456-byte packet sets. Identity requires explicit
actor, resource and camera generations; source ticks must be consecutive,
presentation receipts increasing, and source timestamps strictly increasing
within 100 ms. These values must eventually be supplied by verified producers.
The isolated fixture supplies them explicitly; it does not prove live producers.

The original non-XY bytes must match exactly, and each XY delta is bounded to
four pixels. All corners of all 13 records must share one rigid dx/dy;
shear, scale and per-sprite drift are refused. Identity/state/time discontinuities reset the pair to a fresh
baseline; malformed input clears it. Sampling outside the bracket refuses,
never extrapolates, and leaves the caller's result untouched, including on
allocation failure. Sampling uses integer source timestamps, not a monitor-Hz
multiplier. The actual packet fixture checks the source midpoint and sampling
at 60/75/120/144/165/240 presentation rates without invoking actor updates.

No production capture, presentation loop, setting or GPU dispatch calls this
helper. Source ownership, live resource lifetime/ACK and full camera snapshots
remain mandatory integration gates. A numeric generation supplied by a caller
is a contract, not independent evidence. Until those gates are wired and checked,
the normal game presentation remains solely responsible for the visible frame.

## Original actor reset and binding boundary

The packet fixture now runs original `125c00..125e80` initialization and binding
statements instead of manually setting alpha, scales and texture slots. The
architectural VU VF0 constant is initialized explicitly. Descriptor lookup is
an isolated boundary returning the already parsed real HSE descriptor; slot IDs
are read by the original binding code from the pinned ELF. It checks all 32
slots, the five real image IDs and refusal slots, default channels/scales and
original animation reset fields.

A fixture-local generation callback advances only after the original initializer
returns to its saved caller. Reinitializing the same actor address then binding
the same subject is explicitly tested: the owned pair refuses the changed
lifetime, even though the subsequent cel and resource identity match. This is
source lifecycle evidence, not an installed runtime hook or proof of all other
creation/destruction paths. Production texture/state services and packet flush
remain outside the fixture; 13 primitive records are not a complete GS stream.
