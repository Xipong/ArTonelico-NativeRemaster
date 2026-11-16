# CRI shared-buffer transport contract

Addresses: IOP offsets relative to qualification base 0x100000, EE addresses
absolute in pinned retail boot ELF and its generated EE functions. No guessed audio executed.

## Confirmed transport open/close

EE 0x3b2b90 sends RPC service 0x90000200 command 2, input 16 bytes / output 4 bytes.
Request little-endian u32 words: slot, EEbuffer, IOPbuffer, totalBytes.
IRX handler+0x720→+0x9d0 checks slot<16, EEbuffer%64==0,
IOPbuffer%32==0,totalBytes%64==0; occupied slot returns 0.
Record=base+0xe290+slot*0x44. Return is record address, not PCM handle.
It zeroes the full IOP buffer and marks record active.
EE 0x3b2c00 sends command 3,input 4 bytes (record pointer),output 0;
IRX+0xae8 clears exactly 0x44 bytes at that pointer.

Record fields proved by +0x9d0 and +0xb24:
* +0 byte active; +1 phase; +2 initialized flag.
* +8 sequence (starts0).
* +0xc IOP buffer; +0x10 payload bytes=totalBytes-64.
* +0x14 IOP tail=IOPbuffer+payloadBytes.
* +0x18 EE buffer; +0x1c total bytes.
* +0x20 consume callback, +0x24 opaque argument.
* +0x28 produce callback, +0x2c opaque argument.
* +0x30..0x3c DMA descriptor {IOPbuffer,EEbuffer,totalBytes,attributes0}.
* +0x40 submitted transfer id.

This is a shared block handshake, not a circular sample buffer. Tail+0x3c
holds the sequence counter, i.e. IOPbuffer+totalBytes-4.

## Actual consumers / pump

+0xe14 sweeps all 16 active records and invokes +0xb24. Pump invocation from
+0x912c→+0xe14. In +0xb24 when phase1 and received sequence is newer than
record+8 (signed comparison), consume callback receives (opaque,IOPbuf,payload).
It copies the observed sequence and clears phase. In phase0 it invokes produce
callback, increments sequence, writes the tail counter, submits the entire
block to EE with sifman7, then sets phase1. No audio sample clock is encoded
by these counters. Native sifman7 completes its validated copy synchronously.

Startup installs slot1 consume+0xea0/produce+0x10f8 through +0x1408;
slot0 +0x8f60/+0x900c through +0x9228. Slot1 consumer parses 0x10-byte command
records and calls decoder/playback routines. Thus admitting these slots as
arbitrary byte buffers would inadvertently admit a command interpreter.

EE 0x3b2d20 mirrors record ownership, calls RPC2, then stores the IOP handle at
EErecord+4 and configures EEbuffer/tail. At EE 0x3b7f40..0x3b7f70 the actual
caller opens slot1 with total 2176 bytes (2112 payload+64tail), aligned private
IOP allocation. Another open call exists at EE 0x3bc478..0x3bc4a8.
EE 0x3b2ed0 onwards /0x3b3054 onward handles the reverse EE-to-IOP descriptor.

## Safe next test / wrapper

Do not open raw arbitrary RPC2/3 to game callers. A typed OwnedTransport should:
1. Validate EE ownership and nonoverlap (including RPC scratch), aligned64,
   complete span. Allocate+align native owned storage; keep original allocation
   address for release. total>=64, multiple64, bounded; require payload>0 for
   any future pump test. Underflow is not rejected by the original function.
2. Use an isolated non-callback slot, e.g.15, and issue real RPC2.
3. Validate returned pointer equals the admitted record for that slot; do not
   expose arbitrary native addresses as trusted close arguments.
4. Test duplicate open returns 0, close clears record, reopen succeeds; maintain
   generation-based handle validation after reset/destruction.
5. Close before releasing native buffer; never free EE storage owned by caller.
6. Keep legacy route and PCM output untouched.

A second test may drive the actual pump and verify payload+tail round trip only
once the pump's real task cadence is established. Do not infer a PCM
open/init/status/stop sequence from these generic transport calls. Commands
0x408..0x411 map to callbacks+0x12b8,+0x13d0,+0x1408,+0x1494,+0x14c8,
+0x150c,+0x152c,+0x154c,+0x156c,+0x1590, registered by+0x1614. Their deeper
buffer/decoder contracts are not yet sufficiently qualified for synthetic PCM.

## Typed native ownership implemented

`Session::open_transport(slot, ee_buffer, total_bytes)` validates the whole EE
span, 64-byte EE alignment, callback-free qualification slot15 only, total >=64 with 64-byte granularity,
heap capacity and overlap with this session's live transports. It allocates
native-owned storage and invokes the real RPC2 handler using a local bounded
request/reply buffer. No scratch bytes are written into game EE RAM. The returned
record must match the pinned module's exact slot table before admission.

The public `Transport` token contains a weak session identity, generation/serial and
payload length, not an IOP pointer. `close_transport(token)` resolves only an
owned live handle, invokes real RPC3, then releases storage. Reset invalidates
tokens and discards the native heap/tasks together. Exceptions after partial
native execution latch the session as failed and retain potentially live storage
until reset rather than freeing underneath the driver. Reused slots and
aliasing EE buffers are rejected before native execution.

The generic SIF callback remains restricted to control RPC0/1; RPC2/3 are exposed
only through the typed ownership methods. No global server is registered, no
legacy shared buffer is hijacked, and no PCM playback is claimed. The real-module
UBSan fixture exercises slot15 open, duplicate/overlap/bad-alignment rejection,
close, stale close, reopen and reset invalidation. Slots0/1 used by the actual
command transports are rejected, not merely left unused by the test. Cross-session
close is rejected by token ownership even when generation/serial happen to match.
