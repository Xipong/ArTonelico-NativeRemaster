# Original PCM producer to native queues

This optional private-input test replaces the manually populated queues in the
previous queue-PCM proof with the original EE PCM transfer worker. It does not
install a new game audio owner or enable loop takeover.

`test_music_pcm_producer.py` pins and extracts original `3C0D10` (producer),
`3BBAC0` (descriptor split), and `3C1080` (32-record DMA completion gate), alongside
the previously qualified serializer and transport pump. No original executable
bytes, generated function bodies, music or IRX images are committed.

The authored fixture supplies two source queue leases containing 2048 asymmetric
stereo frames and vtable adapters. Destination acquire/return/publish operations
use actual CRI native queue RPCs. A checked DMA adapter copies into a native-owned
allocation, while the original worker retains the descriptors and defers source
retirement and destination publication. The test checks:

- rejected DMA returns the destination reservation without publishing or retiring;
- accepted DMA copies bytes but queue-readable length stays zero;
- a busy DMA token prevents the original outer worker from committing;
- completed DMA permits exactly one source retirement and destination publish;
- a full destination queue applies backpressure without another DMA or retirement;
- original pan/run serialization and actual IRX ACK/mixer yield exactly the 2048
  expected asymmetric stereo frames, with signed-floor gain calculations;
- dropping the separate transport DMA fails the ACK assertion.

Run with private `AT1_GENERATED`, `AT1_ELF` and `AT1_MODULES_FP` inputs. The bounded
native IRX fixture uses UBSan, not ASan. It does not build the game.

The source queue/vtable association, setup RPCs, cache operations and DMA completion
status are supplied adapters. The outer worker's final transport-poll boundary is
observed rather than executed there; the original transport pump is exercised
separately afterward. This is not automatic game decoder-queue association, real
SIF hardware completion, a device/listening test, save-state ownership, or live
HD replacement qualification. Existing source-bound PCM replacement remains the
safe production route; no second standalone player or shared queue takeover is
introduced by this checkpoint.
