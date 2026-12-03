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

`tests/runtime/test_native_viewer_wait.py` separately executes pinned original `106aa8..106b50`
wait-accounting statements and `343570..343600` polling statements. The viewer
calls `106b50 -> 106a0c`; this computes `ceil(timer0 / 262)`, pads to display
state `+72` through sync calls, records accounted fields, and requests one final
sync when `+72` is nonzero. It does not justify blindly multiplying animation
updates by the desktop refresh rate. The test covers target values 0–3 and
seven elapsed timer values around the 262 boundary.

The original retail synchronization reference (`106c68 -> 33dc68 -> 343570`) clears INTC status bit 2,
waits for it, then clears it again. Runtime `hw.cpp::vblank_start` raises interrupt
2. The source polling test checks that a missing event suspends at `3435b0`,
then only a supplied event allows return with the stack restored. Interrupt
control and MMIO are explicit fixture boundaries, not actual host scheduling.
The movie-active alternative through `3a02f8` and the full viewer loop remain
outside this fixture. Presentation cannot replace these source synchronization
conditions; the fixture does not change live interpolation or timing.

The production cadence owner uses an EE VBlank event for the common field,
battle and menu waits. It keeps the original field quota and elapsed
scanline accounting, exposes the same field parity when the game requests
it, and latches input and advances IOP on the existing VBlank path. A parked
wait preserves the runnable thread's priority and advances system work to
the next device or scheduler boundary. Movie dispatch still owns movie
updates and waits.

[The frame cadence fixture](../../tests/rendering/presentation/test_native_frame_finish.py)
binds the field and battle call sites in the retail ELF, compares both
frame accounting paths with the original AOT and checks a checkpoint
between arming and consuming a VBlank event. It also checks the latched
status and interrupt-control boundaries. The [graphics boot fixture](../../tests/rendering/presentation/test_native_graphics_boot.py)
exercises the native scanline timer's start and reset at the matching source
boundaries.

## Native draw ownership

The timing and polling checks above use original CPU statements as a bounded
reference. Current production graphics synchronization is exercised by
[`test_graphics_sync.py`](../../tests/runtime/test_graphics_sync.py); native
presentation preserves the source timing boundary without a graphics packet
executor.

The former same-cel packet fixture and packet-set reconstruction have been
removed. Current geometry acceptance uses the original source records and the
native draw they publish:

- [`test_hse_screen_source.py`](../../tests/rendering/effects/test_hse_screen_source.py)
  compares source HSE geometry, tint and ordering with native screen commands.
- [`test_effect_hse_source.py`](../../tests/rendering/effects/test_effect_hse_source.py)
  checks effect owners and source CPU continuations.
- [`test_native_animated_strip.py`](../../tests/rendering/geometry/test_native_animated_strip.py)
  checks animated strip vertices, resource selection and source callbacks.

Queued draws retain immutable resources and explicit vertex/material values.
Presentation interpolation consumes those native snapshots; it must not change
the source animation timer or rerun a source producer. Actual scene continuity,
physical presentation pacing and pixel acceptance still require the matching
PLAYER route and displayed source captures.
