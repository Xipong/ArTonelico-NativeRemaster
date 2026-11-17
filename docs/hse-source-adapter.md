# Borrowed source adapter, owned observation session

`SourceAdapter` owns the source-specific pending Reset/Draw records and borrowed
RAM/configuration state. Its private storage references, but does not own, the
separate CPU-free `Session<Receipt>`. That session must outlive the adapter. Copy
and move operations are disabled; construction cannot bind a temporary session.
The default adapter is constant-initialized and remains disabled.

Existing instrumentation entrypoints remain free functions that dispatch to the
same singleton adapter. Their bodies have moved into the adapter without changing
validation, register-read, short-circuit, cancellation or publication order.
Session capacity is still checked before reading the source output. Return
addresses retain their existing 64-bit/32-bit source distinctions.

The temporary writable source aliases are removed. Observer queries return
copies of the pending draw, enable state or borrowed MemoryView; none pins RAM,
extends actor lifetime or grants scene permission. DMA append copying still uses
the same pointer and extent after the same source/range checks, through MemoryView
instead of a writable namespace pointer. Consuming receipt semantics are unchanged.

Portable tests check private storage, disabled callbacks, source mapping and native
session lifetime separation, rejection of copy/move/temporary bindings, and the
singleton wrappers. The observation test no longer injects arbitrary pending
source state: populated active observations are exercised by the original-source
DMA/lifecycle fixture, while the portable test checks copied data and receipt
queries. Existing golden Session transitions remain intact.

This is an internal refactor, not a new public multi-context API. The game still
uses one producer and one source adapter; independently constructed disabled test
instances do not establish concurrent/multi-scene support. No live activation,
thread safety, global-symbol ABI, numeric-motion change or scene ownership is
introduced.
