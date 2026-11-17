# Original stream handle to command packet boundary

The private-source acceptance test executes pinned original `3B8608..3B89A8`
constructor code and `3B7AB0..3B7E20` command serialization. It checks free records
at positions 0, 7 and 15, exhaustion of all 16 records, rejected RPC creation and
failure to allocate the second channel. A successful creation stores the supplied
RPC reply in record+32. The serializer emits pause/resume opcode 2 with that exact
handle, not the EE record address, channel address or table ordinal. Repeated
serialization without a changed request emits no duplicate command. A wrong-field
handle mutant is rejected.

Channel allocation, channel callback binding, vtable queries and RPC replies are
explicit supplied dependencies. This is not a real IOP allocation, SIF transport,
command acknowledgment, stream start, audio output or live HD playback test. The
requested/sent run bytes at record+80/+81 describe local serialization only.

Read-only caller tracing identifies game object H+12 as the output stream record:
`3A70DC` calls `3A0CE8` (which forwards to `3B8608`), and `3A70F0` stores the result.
H+8 is a different decoder object. The pause path `3A96F0` uses H+12 through
`3A0D80` / `3B8BD0`. This caller association is source inspection, not executed by
this fixture. It does not authorize matching a separate native Session handle by
number, nor redirecting commands away from the original shared queue.

The practical HD path remains source-bound replacement of completed PCM while
keeping original game transport. No second player or automatic ownership takeover
is introduced. Experimental loops remain opt-in. Private generated source and ELF
are extracted only during the test; neither original code nor media is committed.
