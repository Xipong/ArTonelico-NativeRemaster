# Original EE command pump to actual native IRX acknowledgment

This private-input test connects the pinned original EE callback registration,
command serializer and transport pump to a separately instantiated compiled retail
CRI IRX host. Real native RPCs create two channel queues, a stream handle, and the
slot1 transport. The EE stream record contains that returned handle, not a guessed
numeric substitute. A bounded DMA adapter copies the original descriptor's exact
2176 bytes into the owned native allocation; cache calls remain supplied no-ops.
The native IRX service consumes the run command and copies its acknowledgment back
to EE RAM through the existing native library bulk-copy service.

No acknowledgment counter is manually advanced. The original EE pump submits
sequence1 and observes actual IRX ACK2, then submits pause sequence3 and observes
ACK4. Repeated pumping before native service does not overwrite or resubmit the
pending packet. Each wait has at most128 explicit clock quanta of6144*128 EEcycles.
A dropped-DMA mutation must fail waiting for ACK2. The initial14ms trial was too
short for this service schedule; increasing the bounded clock interval, not writing
an acknowledgment, resolved that test timeout.

The transport and EE stream records, response callback, cache effects and EE-to-IOP
DMA adapter are fixture-supplied. Native queues are not filled with audio, no opcode0
play command is emitted, and no output initialization is requested. This proves a
specific actual command/acknowledgment round trip, not the whole game scheduler,
real SIF hardware timing, sound output, audio queue refill, save/load ownership or
live HD synchronization. The caller still owns one isolated host and clock.

Production Session RPC admission is not broadened. No global game server is
replaced, and no second player is started. Existing completed-PCM replacement can
continue through the original game transport; taking that shared transport away
requires separate lifecycle and persistence qualification. Original IRX/source/ELF
bytes are private optional test inputs and are never committed.
