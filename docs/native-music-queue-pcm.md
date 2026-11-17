# Original command transport with actual native PCM queues

This extends the actual-IRX acknowledgment boundary with initialized native output
and real PCM queue contents. Two queues receive 2048 distinct asymmetric samples
per channel through original queue acquire/commit RPCs. The pinned original EE
serializer emits its own hard-left/hard-right pan commands and run command, using
the actual stream handle returned by the native constructor. The original EE pump
submits those commands through the bounded checked-copy DMA adapter. The actual
native IRX consumer acknowledges them and drives the native mixer.

The fixture compares all 2048 stereo frames in order against an independent signed
floor reference for input gain 32767 and both master gains 32766. Leading/trailing
silence is allowed; a missing, repeated, reordered, downmixed or inverted channel
sample is not. A later original pause command receives actual ACK 4. Dropped DMA
must fail waiting for ACK 2. Tests use UBSan, not a full game build or device run.

This is still an isolated host. PCM is fixture-authored, not supplied by the game
completion callback; EE records, initialization RPC calls, cache callbacks and the
EE-to-IOP DMA copy adapter are supplied. No HD file, original game scene, game queue
producer/refill, save-state handoff or listening test is implied. The initialization
RPC 0x40c starts the native output lifecycle, unlike the earlier ACK-only test.
No output device or global game SIF server is attached. There is exactly one host
owner and one explicitly advanced clock. Production takeover remains disabled.
