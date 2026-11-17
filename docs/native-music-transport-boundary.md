# Original command transport boundary

The pinned private-source test executes original callback registration `3B2F30`,
transport pump `3B2F40..3B30B0`, and the full `3B7AB0` stream command serializer.
It supplies a transport record, one stream record, cache-operation callbacks,
DMA acceptance replies, and an acknowledgment counter. These are explicit fixture
inputs, not a connected SIF implementation or an actual IOP acknowledgment.

Four cases cover immediate DMA acceptance, one rejected DMA attempt followed by
acceptance, disabled transport, and disabled global transport service. The actual
pump registers and calls the serializer through transport+40, transmits an opcode2
packet bearing the stream's exact handle, records its sequence and pending state,
and does not serialize or overwrite the buffer again while acknowledgment is
missing. A supplied newer acknowledgment invokes the response callback and clears
pending; this case disables new submission to isolate response handling. Removing
the state gate is a negative mutation that exposes a second, overwritten packet.
The original DMA retry loop is exercised with a bounded supplied 0→73 reply; this
does not prove recovery from a permanently unavailable DMA service.

Read-only initialization tracing shows `3B7FC4` installing `3B7AB0` through
`3B2F30` after creating transport slot1 through `3B2D20`. Initialization and the
response callback's body are not executed by this fixture. Cache callbacks do not
emulate cache coherency. The test neither allocates a real IOP stream nor advances
a native Session, renders sound, or qualifies live HD synchronization.

Local serialization is not acknowledgment. A separate producer cannot safely take
over one handle while the game owns this shared asynchronous queue. Existing
source-bound completed-PCM replacement retains the original transport; no takeover
or default-on experimental loop change is made here. No original code or media is
stored in the repository; tests extract pinned private source at execution time.
