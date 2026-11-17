# Real-prefix 16-slot ADX scheduler acceptance

The pinned original `0x3AC278..0x3AC2E8` dispatcher scans sixteen 60-byte
slots, calls the original decode-job body for allocated slots, and advances
the phase from armed (1) through decoding (2) to complete (3). This test
executes that dispatcher, its job body, and original stereo callees, comparing
original arithmetic with the current production native block instrumentation.

Inputs are the first eight stereo ADX blocks of all 121 real stream members,
read privately from the verified disc. Each job uses the actual four header
history values and coefficients calculated by the pinned original builder and
cosine path. The 13 nonzero-history members are therefore not silently zeroed.

Eight batches cover all members, including all sixteen slots and a partially
populated final batch. Each batch tests:

- All allocated jobs armed: actual dispatch and completed block counts.
- A mix of inactive slots, idle/armed/decoding/complete phases: skipped jobs
  keep their phase, completed count and both PCM buffers untouched.
- Low-budget unwind: original/native preemption count, PC, complete CPU and
  RAM must agree at the unwind boundary. This does not simulate later resume.

Every case compares the full CPU (including cycle budget) and all 32 MiB of
RAM. The acceptance has 24 cases, 181 completed jobs and 1,448 accepted native
stereo blocks. A mutation that scans only fifteen slots must fail, proving the
last slot is observed rather than silently excluded.

Run `test_native_adx_real_scheduler.py` with `AT1_GENERATED`, `AT1_ELF` and
`AT1_DISC_PAK`; absent private inputs cause an explicit skip. Native C++ runs
with UBSan, and the coefficient helper runs with ASan/UBSan. Original extracted
code and audio prefixes are temporary/private only and are never committed.
No game executable, release or full build is produced.

## Boundary, not a live playback claim

The fixture constructs the initial allocated job slots and supplies their
compressed prefixes. It does not execute the AFS producer, the main game's
frame loop, the driver/DMA queue, lossless replacement provider, host mixer,
audio device or save/load. It does execute the original slot iteration and
job decoder rather than pretending a decoded job already exists. This closes
that bounded scheduler step, not the whole stream-to-speaker path. Existing
replacement/loop tests remain separate evidence; experimental loops remain
opt-in/default off until live qualification. There is no new playback owner
or change to original fallback.
