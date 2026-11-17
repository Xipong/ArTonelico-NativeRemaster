# Original completed-job publication through native audio queues

This private-input test closes the authored source-lease boundary of the previous
descriptor-bridge proof. Both per-channel source rings are now original EE
circular queues (`3BA220`), with the game's 16384-byte capacity and 192-byte tail.
Full original publication (`3A1BB0..3A1D78`), rather than just its accounting tail,
feeds those queues before original PCM DMA processing begins.

Eight explicitly supplied completed jobs contain 256 stereo PCM frames each.
Each job leases 288 authored compressed-source bytes and 512 free PCM bytes per
channel through the original circular-queue methods. The fixture supplies decoded
PCM in those leased spans. Original publication splits/returns the source
reservation, publishes both output descriptors, advances exact frame/byte counts,
and acknowledges the completed original job slot. After eight jobs, each output
ring contains 4096 ready bytes and the compressed source reservation is returned.

From there the qualified original producer and DMA gate copy the PCM into native
storage, original local descriptor queues and the slot-0 bridge publish it to
actual IRX descriptor queues, and original slot-1 pan/run controls deliver exactly
2048 asymmetric stereo frames through the native mixer. The independent gain
oracle uses signed-floor multiplication. Actual ACKs, rejected DMA, busy-token
holding, exhausted source behavior, and original free-span return remain checked.
Skipping publication fails frame accounting; dropping transport DMA fails ACK.

The source queue adapter from the previous fixture has been removed, not merely
left active behind a different test setup. Circular/local vtable addresses are
verified against the private ELF, and extracted bodies plus entry mappings are
pinned. No original executable, IRX, generated code, headers or media are committed.
The runner builds a bounded UBSan test, not the game.

## What this does not prove

Decoded PCM, completed decoder/job state and compressed bytes are authored fixture
inputs. The test does not execute ADX decoding or the replacement provider to
produce them. It does not infer an automatic source association, live game
scheduling, hardware SIF timing, device/listening quality, or save-state safety.
Cache/locks under a serialized owner, DMA copying/status, initial transport setup
and setup RPC dispatch retain the prior explicit adapter boundaries. Production
replacement admission, fallback, transport ownership and loop defaults do not
change. No second standalone player is attached to the game's shared queues.
