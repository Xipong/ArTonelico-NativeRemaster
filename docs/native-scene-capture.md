# Source-bound scene observations and the replay boundary

`--scene-capture user-data/scene.json` opts into bounded read-only observations
on the native window route. The parent directory must already exist; the launcher
rejects outside-user-data paths, reparse points, existing files and external GS.
The runtime independently uses exclusive creation. Nothing is uploaded. This is
a diagnostic option, not a player setting and not an interpolation switch.

## What actually runs

The production resource/AOT stage binds complete original ELF and generated AOT
bodies by SHA-256, then adds observations to the real `0x1b248c` wrapper entry
and `0x1b24b0` epilogue. Its calls remain original:

- `0x1af380` walks actor slots **1..29**, calling `0x1b5034`.
- `0x1afcf0` and `0x1b0fc0` execute afterward, unchanged.
- The update wrapper `0x1b2458` calls `0x1af328` separately. It is never driven
  by native presentation frequency.

The observed actor renderer temporarily adds shake at object+400 to position
at object+96, builds matrices in render context `0xd01850`, calls the guarded
sprite route `0x127a88 -> 0x127abc` (or alternate effects), and restores position
through `0x1b5298`. It writes working render and guest state. Calling it again
from a GPU timer would **not** be a pure render-only operation.

When explicitly enabled, the entry copies all 30 registry records (432 bytes
each, including slot0 as an **observation**, not proof of slot0 draw coverage)
and 1184 bytes of render context. The epilogue records context after drawing,
checks table identity and restoration of actor position words. Each record owns
its bytes; original addresses are provenance, never live renderer resources.
These opaque context bytes are not mislabeled as a fully recovered camera.

Capture is fixed-size, with one pending and one retained record. No per-frame
allocation, disk write, guest-memory write or CPU mutation occurs. Default off
cost is a relaxed enabled check at each boundary. Watched memory, changed source
code, unsupported/duplicate actor pointers, mismatched stack ownership or a
changed source frame reject the observation. A new entry invalidates an orphaned
pending transaction. The newest completed record is written once after EE exit.
Failed observations retain the last completed record, explicitly identified by
source frame and transaction, plus rejection/interruption counts.

## Battle HSE: separate ordered DMA observation

The same `--scene-capture` report includes `battle_hse`, independently of the
world-sprite result. The battle AOT producer adds PRE callbacks at `0x12820c`
and `0x1285c0` and clears the active writer at `0x12fe90`. It verifies the
original ELF words and complete generated units, and reuses the existing body
callbacks without requiring desktop-pointer admission. The 112-byte sprite
join is unchanged.

The report keeps the latest 256 qualified CPU packets and records evictions.
`dma` stays `null` unless the same 176 bytes, source frame and scratch write
revisions match a normal channel-2 transfer from the original bank start.
The DMA row identifies that transfer's EE sequence, address, QWC and relative
byte offset. The verified copy is handed to the existing PATH3 delivery owner
in place of the scratch pointer; it does not create a new queue message or
bypass masking. Reset, state load and unwind retire unmatched claims. Writing
and restoring the same bytes does not restore their ownership.

`tests/test_battle_hse_packets.py` exercises the retained retail AOT inputs,
the host callback and the production DMA handoff with a controlled GIF sink.
It does not prove live GIF primitive consumption, GPU completion or any new
presented frame.

The repository-local `tests/test_native_packet_transport.py` additionally
enables this observer through the production DMA delivery, PATH3 masking and
GIF parser bodies. Eight selected boundary cases compare observation on/off:
direct, render-queue and EE/VU/render delivery, both scratch banks, identical
neighboring packets, source overwrite before queued consumption, a masked
PATH3, an incomplete IMAGE predecessor, ABA writes, reset and unsupported DMA
mode. A matching DMA receipt may still describe bytes consumed as IMAGE data;
the test requires `gif_identity_proven=false` and `gpu_identity_proven=false`.
This uses a controlled producer witness and a recording GS sink. It verifies
the software handoff and register order, not retail producer or GPU identity.

A Windows run through the public launcher (`cae67f64…`) completed 31,000
refreshes. In the first battle, all three observed HSE packets matched the
channel-2 handoff to PATH3 (frames 30189, 30380, 30381; cels 10 and 11;
no evictions). This confirms the live handoff, not consumption by GIF or GPU.
The private run receipt is `at1-first-battle-dma-live-retry-385bb9caf20c4dd695ba6fb0b543ffd5`
(`kept/out/hse-witness.zip`). Keep the report private.

A separate sanitizer fixture carried the owner across PATH3 masking, both
queue drain routes and actual GIF tag parsing to CPU GS primitive assembly.
It passed 84 paired scenarios. Replaying the three captured HSE packets in
controlled stream state produced 9 tagged deliveries and 18 attributed
triangle records matching an independent scalar oracle. `PRE PRIM=0x154`
is a triangle strip, not a sprite. The third and fourth XYZ2 are separate
kick endpoints; ADC may suppress either without invalidating GIF delivery.

The opt-in report now adds `gif_cpu` to each HSE packet row. The same verified
DMA copy and its range token travel as a trailer of the original `kGif` item,
including masked `Held` data and both queue drains. Title, FMV, caption and
separate 112-byte scene joins keep precedence. `gif_cpu` is `null` unless an
actual GIF tag admits the complete PACKED run and its GS CPU kicks agree with
the descriptor positions. A complete run can have an empty `kicks` array. The
ordinals are 3 and 4 among the four XYZ2 descriptors, even if ADC suppresses
the third. Each kick contains the effective context's TEX0 and three vertices
in queue order (`x,y,z,u,v,rgba,q_bits,s_bits,t_bits,fog`). Reset/load retire
in-flight tokens; ordinary EE unwind after the DMA seal does not.

`tests/test_battle_hse_gif.py` passed all three tests on ASan/UBSan: the real
SPSC ring trailer, production DMA/GIF/GS assembly with controlled queue
pumping, both drains and CSR reset ordering, and the three original packets
in controlled stream state via `HSE_WITNESS_ZIP`. The kicks are CPU assembly,
not GPU completion or presented frames.
Test receipt: `logs/agent-runs/at1-accepted-production-hse-gif-6a000c8222614ad9bc30b903f533aebf/kept/out/pytest.log`.

Each observed kick can now carry `raster`: the actual `kind=0` raster command,
its batch and relocated shape/setup/parameter indices, and the status of its
own GPU submit. Direct submit and the post worker use the same queue-completion
listener, without a diagnostic wait. Cull, HW-only, skipped raster, failed and
stale submissions are not marked complete. `queue_completion_proven` is not
`present_proven`: a completed command can contribute no displayed pixels.

The ASan/UBSan raster and present-ACK checks passed 22 tests. Offscreen Vulkan
completed both kicks for each of the three preserved retail packet samples in
submit modes 0, 1 and 2. That establishes command attribution and queue
completion on these inputs, not identity across consecutive live pictures,
visible contribution, or a displayed interpolated frame.
Test receipt: `logs/agent-runs/at1-hse-raster-final-6c11999e851a426692a22befd976b12a/kept/out/pytest.log`.

## Explicit full-scene fallback

The report always states `interpolation_enabled=false`, `replay_enabled=false`,
and `fallback=original-raster`. Missing coverage is not silently inferred:

- background geometry and its draw order/resources;
- slot0's actual draw path;
- camera reconstruction/replay rather than context bytes;
- resource lifetimes and complete GS state;
- actor generation identity across removal/reallocation.

A copied actor pointer, or even an equal pointer and actor ID in two records,
does not prove the same allocation. No interpolation consumer is connected until
these contracts exist. The current GPU retains rasterized pictures and caption
sidecars, neither of which is a full-scene command replay. This stage supplies
source-grounded evidence for that next implementation; it does not create new
animation poses or use image blending as a substitute.

## Checks and limits

The actual original and instrumented outer AOT wrapper execute against the same
CPU/RAM fixture, including yields after each of its three calls. CPU and full RAM
remain identical. Downstream callees are controlled in this test: it proves the
wrapper/hook contract, **not** execution of the whole actor renderer or gameplay.
ASan/UBSan checks immutable snapshots, all30 slots, disabled path, ownership,
code drift, invalid pointers, duplicates, watched memory and frame discontinuity.
The complete resource transform validates source hashes and emits the hooks in
its real build receipt. Canonical/runtime header mirrors, Windows build staging
and source-package inventories include the implementation.

The report includes opaque game-state metadata, not texture/audio payloads. Keep
observations private with other local diagnostics; generated AOT and the original
ELF are never committed by these tests. A Windows playthrough and real scene
observations are still needed before making animation or visual claims.

## Native QHD/UHD widescreen target

A future replay consumer must retain world geometry and recover the camera,
compute projection for the requested aspect and viewport, and rasterize into
2560x1440 or 3840x2160 targets. Enlarging or stretching the captured GS framebuffer
is not that implementation. UI coordinates/anchors need a separate policy;
blindly interpolating the final projection-matrix words is not camera recovery.
The explicit missing-coverage fallback applies equally to resolution/aspect
changes. This observation mode does not change the output resolution.

## Actor-transform input boundary (source-pinned refinement)

The existing SHA-256/FNV-bound `0x1b5034..0x1b52c0` body loads four scalar
words at `0x00a0ff98..0x00a0ffa7`. These are an additional global origin vector,
not contained in the actor records or context. The observation now owns those
16 bytes before and after the wrapper and reports `origin_unchanged`. A change
is preserved as evidence, never treated as a stable interpolation input.

The proven data flow is:

1. actor position `+96` is temporarily offset by actor shake `+400`;
2. the global origin is added to that temporary position;
3. the matrix at context `+80` transforms the sum into context `+384`, the last
   column of the matrix beginning at context `+336`;
4. context `+144` multiplies that matrix into context `+208`;
5. the sprite builder at `0x127abc` can further scale the working matrix using
   actor `+204` and `+208` (sprite-state offsets `+140` and `+144`).

These are observed arithmetic/data-flow roles, not proof of complete camera
semantics. In particular, interpolating only actor position or the final GS XY
coordinates misses origin changes and camera transforms. The renderer's retained
compute commands still have no proven association with actor allocation identity
or producer-owned primitive spans. `actor_generation_identity_proven=false`
remains explicit even when two source frames have equal registry pointers.

Regression executes two sequential source observations and all four original
wrapper yield cases, comparing the entire CPU and 32 MiB guest RAM against the
uninstrumented wrapper. It also verifies owned origin bytes after live mutation
and detection of an origin change inside the draw transaction. No extra game
update or draw call is introduced. This is still diagnostic evidence, not an
interpolated-presentation implementation.

## Producer-to-packet evidence (packed sprite arm)

Two additional opt-in observations now bracket the actual packed sprite writer:
`0x127f08` before its 112-byte reservation/write and `0x128728` after completion.
Complete producer ELF spans `0x127abc..0x128000` and `0x128000..0x1287d8`, and their
AOT bodies, are source-bound before instrumentation. Runtime checks cover the
same code. The untouched writer reserves seven qwords and emits the packed GIF
tag/register sequence `60ab400000008001 / ffffffffff535316`.

A capture is attributed only when the saved sprite caller is `0x1b5294`, context
is `0xd01850`, sprite-state register `r20` equals an observed actor address +64,
and the same stack/component/context/actor and registry slot still own completion.
Only aligned, bank-contained scratchpad spans are accepted. Each retained record
owns the full packet, two local/projected vertices, working transform, component
ordinal and source-address provenance. Packet reads never replace or edit guest
bytes. Clipped or alternative polygon paths without this begin marker produce
no attribution. Orphans, source drift, changed owners and malformed tags reject;
capacity is fixed at 256 records with explicit overflow reporting.

The regression executes the original AOT packet-writing arm, not a rewritten
mock producer: both scratchpad banks × four mirror branches × depth override
on/off (16 cases), comparing full CPU, guest RAM and scratchpad against the
instrumented version under ASan/UBSan. It also checks owned-byte persistence,
JSON transport, invalid callers/bank crossings/owner changes and capacity refusal.
The full production resource stage emits 179 source files and 13 hooks.

This establishes a source-grounded **actor → produced packet** observation, not
allocation-generation identity, consumed-DMA identity, or GPU primitive identity.
The report explicitly keeps `sprite_gpu_identity_proven=false`. There is no
matching by pixel appearance, no packet rewrite, no positional lerp, and no
interpolated presentation. The separate provenance diagnostic now checks scratch revisions, DMA ownership
and exact packed-sprite GIF/GS assembly. GPU batching, complete draw-order
coverage and generation/camera semantics still require proof; see
`native-scene-provenance.md`.
