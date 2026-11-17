# Native fill / LZR observed-write witness

`test_hse_native_bulk_revisions.py` compiles the current production
`at1_native_memory.cpp` and `at1_native_lzr.cpp` bodies, omitting only their local
includes in an isolated CPU/RAM fixture. Their existing world-registry write
notification is redirected to the bounded HSE revision ledger **only in this
test**. Production notifications and runtime behavior are unchanged.

Synthetic inputs exercise the actual fill fast path and all four native LZR
token families: single literal, literal run, repeated-byte fill and overlapping
forward backreference. Observer off/on runs compare output bytes, CPU registers
and budget. Repeating already-present output still invalidates the watched range.
Insufficient budget and a malformed later LZR token refuse before output writes
and leave the stamp valid, checking the actual preflight boundary.

This establishes a usable observation seam in these two bulk writers, not whole
runtime coverage. No original asset or generated game source is embedded.
Native resource loading, SIF/CDVD, direct pointers, loaded EE libraries and other
uncovered paths remain blockers for exclusive packet-buffer provenance. The
ledger is not wired into live provisional acceptance or replay.
