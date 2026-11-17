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
