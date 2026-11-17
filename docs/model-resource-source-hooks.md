# Dormant source-bound model resource lifecycle hooks

These diagnostic hooks do not arm model transport or enable rendering, wide
Shop mouse, or input admission. There is no production `configure(..., true)`
caller. Disabled callbacks only read CPU register values into a value record;
they do not read RAM, alter the CPU/budget, allocate, or post queue messages.
Configuration and observation belong to the EE thread while execution is
quiescent. External state restore/restart must clear/reconfigure the diagnostic
session before reuse. No cross-thread API or save-state lifetime claim is made.

The session binds the actual Shop root frame (`2dd488`, 73584 bytes), its
initializer (`2dbaf0`, original `13cb48` callback return `13cc04` and saved
`2dd4f8`), and exact preview constructor stack. Initialization is phase0/FFFF,
with zero installed state-count. Preview mode5 is established only after the
four model constructors, so draw-time mode5 admission is not used during load.

The source sequence is `31d610 -> 31d640 -> 3202dc -> 14f43c`; model reset,
loader completion and ready seams bind the ordinal, original filename table,
object address and every checked saved continuation. A completed initializer
requires four authenticated live resource generations. Destructor/reset/free,
Shop destruction and root exit invalidate receipts, including the original
stale nonzero presence field. A nested reset or free during construction rejects
the pending generation. Unknown frees remain deliberately conservative.

Exact complete AOT and ELF spans are pinned in the instrumenter. Runtime
configuration/active observations check the corresponding original instruction
bytes with SHA-256; drift disables the session. The source checks are diagnostic
and opt-in, not a measured fast gameplay path. The production order remains
Recipe -> Menu -> resource. Only exact, same-PC reviewed prior Shop/Menu
observer prefixes are normalized for the source pin; instructions and prior
observers remain in the generated output.

## Evidence and limits

- Default-disabled and rejected configuration callbacks preserve the complete
  CPU record and budget under ASan/UBSan.
- Optional private-original controlled lifecycle tests cover four strict model
  identities and 21 negative source/extent/retirement/drift cases.
- The private original `3202dc` wrapper selected all four filenames from the ELF
  table and executed actual constructors, relocation and completion through the
  instrumented `unit_0013` adapter. Outer Shop frames, resource I/O and allocator
  were supplied boundaries, not execution of the whole Shop root/initializer.
- A separate original-wrapper probe exercised 11 rejected hook-event variants.
- Seven-owner source round trips, duplicate/drift/moved-observer rejection and
  production Recipe/Menu composition are checked without a game build.

Load provenance/lifetime is not post-relocation model integrity, callback graph
ownership, an exclusive DMA batch, final worker consumption, GPU bounds, full
Shop clipping/occlusion, or an ACK. Those conditions remain separate gates.
No private model bytes, disc data, generated retail code or screenshots are
included in this change.
