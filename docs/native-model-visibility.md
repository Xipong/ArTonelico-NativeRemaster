# Native model visibility at the retail CPU viewport seam

The native widescreen renderer can admit a model rejected only by the horizontal
640-pixel viewport test in the exact retail executable. The decision belongs to
the host renderer. It uses the original completed projection and extends the
horizontal visible interval for 16:9. It does not rewrite a PS2 camera constant,
matrix, projected vertex, return register, or persistent visibility field.

The non-sorted path covers model types 0 and 5. The sorted path can admit type 3
models into an existing draw batch with the same material. Both paths require a
checked HiP resource graph containing supported callbacks. Other models retain
the original culling decision.

## Exact source and admission point

The binding is for the 9,974,324-byte ELF with SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
The input ELF and generated game code remain private inputs to the regression.
Only source addresses, hashes, native code, and test harnesses are committed.

| Source location | Role | Native treatment |
| --- | --- | --- |
| `0x14F4BC..0x14F7C4` | Original model transform, eight-corner projection, W/far tests, and viewport bounds | Executes unchanged |
| `0x14FCCC`, continuation `0x14FCEC` | First model draw caller | One source rejection condition consults the host predicate |
| `0x14FE1C..0x1500B8` | Model manager | Exact caller witnesses select type 5 at `0x14FF18` or type 0 at `0x150018` |
| `0x150194` | Sorted-model cull continuation | Records the owner and depth of a native fringe candidate |
| `0x1501A8`, `0x1501B4` | Persistent visibility writes to object `+108` | Execute unchanged |
| `0x150304`, `0x1503B8` | Sort insertion and type 2/3 batch traversal | Insert and validate tagged type 3 fringe candidates |
| `0x14F7C4` | Additional original render work after a successful native admission | Permitted only after the resource and callback proof |

The source return value remains `r2 == 1` on a newly admitted model. The AOT
condition changes control flow; it does not replace that value with an invented
source result. Additional material, matrix, packet, and DMA work is an intended
consequence of an additional draw. Therefore an admitted model does not promise
identity of the entire original render workload. The host predicate itself is
read-only with respect to CPU registers, RAM, and scratchpad.

The source stage authenticates both complete generated units before adding
the admission hooks. Its strict inverse recovers the original units and
rejects changes outside the reviewed seam. The known fastboot composition is
also supported. At runtime, the cold-boot ELF binding, live function witnesses,
viewport constants, model owner, list slot, saved caller state, and active native
frame must agree. Movie frames are excluded. The callback registry and live SDK
helper witnesses are checked for each horizontal fringe candidate; the proof is
not cached across possible guest writes.

## Sorted type 3 models

The first pass still writes the original rejected flag and leaves the rejected
model's cached transform at `+112` untouched. The host derives the W lane used
by the sort key from the cull's original transform and remembers it for that
list slot. The second pass uses the original visible models' depth range and
the game's original bucket insertion and traversal. Extra entries carry a
marker in the temporary sort list.

A tagged entry joins an already open type 2/3 batch when both material fields
agree with the active material. The renderer verifies the live slot and HiP
packet capacity before drawing it. Expiration of the native frame invalidates
the host admission, and the type 1 and type 4 passes skip tagged entries.
Models that would open a batch or switch material retain original visibility.

## Geometry contract

The original projection writes eight GS XYZ/integer-W records and signed lane
min/max records to its stack frame. Admission requires the completed two-axis
loop and exactly one original intersecting axis. The host recomputes min/max and
compares them with those original records, then verifies that X caused the
rejection and Y already intersects the original interval.

Each projected X and Y must fit the original unsigned 16-bit GS coordinate
range. Every integer W must be positive, and at least one vertex must satisfy
the original far comparison. Nonfinite camera/model inputs, custom clip data,
billboards, incomplete projection, and original early W/far exits are refused.
The native interval uses exact integer arithmetic:

```
0 <= 3 * GS_X16 - 77824 <= 640 * 64
```

The interval test preserves the source's strict crossing and inside-edge
semantics. Expressed in the original 640-pixel viewport, the new horizontal
extent is approximately `[-106.667, 746.667]`. Vertical bounds and source
projection operands are unchanged. A disabled native frame or ordinary 4:3
presentation takes the original decision.

## Why the VU clip path stays original

The standard camera writer at `0x12C914` produces the clip vector at camera
`0xC26870 + 464`. With `D = far - near`, its horizontal scale is `D / 4095`
and its bound is `D / 2`. The original model code copies that vector to HiP
common `+224`. The common upload places it at VU qword 30.

Both the original HiP Clip helper `0x33BDF8` and the audited VU programs therefore
use a horizontal extent of `2047.5` GS pixels about 2048. This is the GS hardware
guardband, substantially wider than the native viewport. It is not the outer
640-pixel viewport reject. Native horizontal admission consequently preserves
the existing Clip/VU calculation, ADC behavior, and packet transport. The
separate [VU source audit](native-vu-visibility.md) records that source chain.

The actual-source regression checks that left and right native fringe boxes
survive HiP Clip, while hardware-outside, far, and exact source near-equality
cases retain their original rejection.

## Supported model state and callback closure

Type 0 is the constructor's default. The owner must be ready and enabled, with
the standard camera and constructor hierarchy binding. The guard excludes the
auxiliary mesh update at object `+96`, custom clipping, billboards, linked
effects, bone rotation updates, and materials 7, 8, and 10 that update source UV
state. The hierarchy parameter must resolve from its node `+28` to object `+40`,
then to the model matrix at object `+320`.

The original initialization registers eight callbacks from the table at
`0x592CC0`. Only these six callbacks are admitted in the complete reachable tree:

| Callback | Address | Relevant mode 2 / mode 3 behavior |
| --- | --- | --- |
| Micro | `0x3360D0` | Derived material/fog/GS parameters; appends source packet references |
| Tex2d | `0x336D70` | Mode 2 is empty; mode 3 queues a texture packet and may change its pending flag from 2 to 1 |
| Tim2 | `0x33AFE8` | Mode 2 is empty; mode 3 queues a texture packet and may change its pending flag from 2 to 1 |
| Shape | `0x338378` | Mode 2 is empty; mode 3 builds or queues source geometry packets |
| Hrchy | `0x338D80` | Computes derived hierarchy/micro matrices; mode 3 is empty |
| Clip | `0x33C190` | Computes guardband reject flags and clears its own parameter slot; mode 3 is empty |

A null callback is allowed for a container. Micro and Hrchy are mandatory and
must be the exact owner nodes recorded by the game constructor. The Anime
callback at `0x339E90` advances animation state in mode 2 and is excluded. Skin
at `0x33CE78` and any unknown callback are also excluded. Mode numbers alone are
not treated as proof that a callback is render-only.

The closure was checked through the exact dispatcher, resource accessors,
matrix/quaternion helpers, packet writers, and their direct/tail calls. Runtime
hash witnesses cover those helpers and the surrounding SDK code. This proof is
specific to modes 2 and 3 reached by the reviewed model render path; it grants no
permission to arbitrary plugin entry modes.

## Resource and packet ownership checks

The guard is a finite read-only proof over the current resource layout. It
normalizes exactly the RAM aliases supported by the runtime, verifies aligned
bounded heap ranges beyond the original ELF/BSS, and rejects duplicate/shared
nodes, cycles, signed-count overflow, foreign IDs, mismatched resource edges,
and unsupported layouts. The conservative caps are 256 nodes, 512 bones, and
256 packet buffers. Exceeding a cap retains original culling; these are not
assertions about every game resource.

Hrchy, Clip, and Shape must share the same micro-record allocation, with Clip
pointing exactly to its first record. Pointer/count fields, resource lookup
descriptors, hierarchy inputs, record headers, model/list ownership, SDK context
metadata, and future guest stack frames are protected against the render write
envelopes. Expected self writes use distinct owner kinds, so a pool descriptor
at the same numeric address as a callback node cannot acquire permission to
overwrite the node's function pointer. Clip's own `node + 28` write is permitted
without requiring that its initial value be zero.

The SDK pool must have consistent aligned cursor/remaining values, bounded
reciprocal links, finite chains, distinct buffers, and allocated source packet
handles. Buffer output ranges may not overlap callback outputs or protected
metadata. Source packet chains may not be the current queue chain. Shape ID
lookups use the original first-match order; the reserved temporary ID
`0x8FFFFFFF` is excluded because a fresh Shape packet would shadow it. An active
nested packet build is excluded, matching the original uncached Shape begin
precondition.

Capacity is proved before admission. Let `Q = 2*Micro + Tex2d + Tim2 + Shape`
be the conservative queue append count and `U` the number of uncached Shape
nodes. An existing queue needs at least `Q + 1` remaining qwords, and each of
the first `U` free descriptors needs at least `4 + 3*bones`. With no current
queue, the first `U + 1` free descriptors each need the larger of those bounds.
When all Shapes are cached (`U == 0`), only the queue bound `Q + 1` is needed.
This follows the original allocator's scan order and excludes buffer extension
and allocation failure during the additional draw. It also supports the first
normal draw that creates a queue from null.

## Validation and practical limits

`tests/test_native_model_visibility.py` requires the exact private ELF and raw
AOT directory. It extracts authenticated original code only into the temporary
test directory and compiles production native code with AddressSanitizer and
UndefinedBehaviorSanitizer.

The first paired fixture executes the original matrix helper, projector, cull,
and both original caller paths. It compares CPU state, complete RAM, and
scratchpad for ordinary/fallback behavior. A newly admitted left or right
fringe reaches the explicit `0x14F7C4` render boundary with the original rejected
return register intact. Unsupported callback/state/alias/capacity cases execute
the actual original continuation and preserve its fallback. The positive graph
contains Micro, Hrchy, Shape, and Clip; it is not an empty container.

The sorted fixture verifies left and right fringe admission in the original
bucket traversal, original visibility and cached transform, and refusal after
frame expiration or a callback change before emission.

A separate fixture executes the original camera clip-vector writer and copy,
HiP Clip, Shape callback/helper, and three original DMA/VIF packet writers. It
checks the emitted matrix REF and mesh CALL for native fringe geometry and
their absence after hardware guardband rejection. Packet begin/end/flush and
allocation are explicit controlled sinks in that fixture.

These tests establish the CPU admission, source fallback, guardband, and packet
writer contracts. They do not execute an entire model's `0x14F7C4` closure as one
unbroken asset-loaded run, and they do not constitute an in-game GPU screenshot
or a full gameplay capture. Anime/Skin models, other sorted model types,
unsupported resource graphs and packet states still use original visibility.
