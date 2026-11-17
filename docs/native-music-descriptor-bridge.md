# Local PCM descriptors through the original queue bridge

This private-input UBSan fixture advances the previous producer test past its
supplied direct queue-RPC adapter. The destination is now the original EE local
descriptor queue, and publication uses the original slot-0 bridge serializer,
actual native IRX bridge consumer and original response handler.

The runner pins original source slices and dispatch mappings for the local queue
constructor/operations, bridge constructor (`3BC5D0`), serializer (`3BC298`),
response (`3BC1F8`), PCM producer, DMA completion gate, transport pump and stream
control serializer. ELF identity and the vtable entry addresses are checked via
the pinned profile. Original bodies and native IRX bytes are extracted only into
a private temporary directory. None are committed.

Two original local queues start with separate native-owned PCM spans. Their
native counterparts are descriptor queues created with RPC `422`, matching the
original `3BBE78` constructor, rather than the circular PCM queues used at the
previous explicitly supplied boundary. Original bridge construction registers
local queue, native queue, direction and EE bridge-record identity with RPC `400`.

The test verifies rejected DMA, busy-token deferral and backpressure. Completing
PCM DMA publishes only to the local ready queue: native readable length remains
zero. The original descriptor serializer then emits two records on transport
slot 0. An actual native ACK, not a fabricated acknowledgment, permits response
handling. Both native queues then contain exactly 4096 bytes. The original
slot-1 pan/run control packets play 2048 distinct asymmetric stereo frames through
the actual IRX mixer, checked with an independent signed-floor gain oracle.
A subsequent empty slot-0 request returns consumed spans through the original
response handler; both original local free queues expose their exact original
native pointer and size again. A pending transport invocation does not serialize
a second request; dropping transport DMA fails the ACK check.

Run `test_music_descriptor_bridge.py` with private `AT1_GENERATED`, `AT1_ELF` and
`AT1_MODULES_FP`. It builds only an isolated UBSan harness, not the game.

## Remaining boundaries

Source PCM and the source queue lease are authored inputs, not a live game decoder
completion. Setup RPC dispatch, cache operations, locks under one serialized
owner, checked DMA copying/completion status, and transport-record setup are
supplied adapters. The outer producer's final generic transport-poll callback is
observed; the exact transport pump is invoked separately at the specified points.
This does not prove automatic live scheduling, hardware SIF timing, device output,
save-state ownership, or automatic HD-pack takeover. Production admission and
loop defaults are unchanged. The result does not authorize a second player to
share the game's queues.
