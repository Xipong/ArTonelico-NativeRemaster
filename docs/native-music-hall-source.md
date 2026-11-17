# Music Hall source input evidence

This checkpoint is test-only. It does not enable a runtime owner or play
music. Private retail data remains outside the repository.

Extra row 6 calls `2D6BDC` (return `2D435C`). The child has a 4768-byte frame,
with caller at +4752, one framework phase, initializer `2D6A04`, and update
`2D6B54`. The list widget is owner+1040. Its source table at `8963D0` contains
99 records, each 16 bytes; record index is not a music track ID.

The actual initializer checks 99 availability bytes at `C3F8A8`. Nonzero
entries are compacted, preserving source order, into an index map at
owner+4540 and label records at owner+3328. Count is stored at owner+4740.
The original Confirm handler maps the selected row through that compact
index, then reads the track ID at table[index]+4 and calls `148B84` only for
a nonnegative ID. Cancel returns 1; browsing/playing returns -1.

The shared CPU fixture executes the unchanged mapping loop, stopping at
the first list-construction boundary. It covers all 99 individual records,
empty/all-enabled lists, and a sparse mixed list, including nonzero values
other than 1. It checks every compact index and label record and verifies
that availability bytes were not modified.

For 1,155 input cases it executes the original indexed-list initialization
and activation prefixes, original selector/update, and original hide helper.
List initialization stops before auxiliary presentation initialization;
activation stops before geometry inspection. Visible-row count and total
count are explicit fixture inputs at those boundaries. Up/Down interior
steps and all row bounds, native return values, and Confirm track-ID routing
are checked. The audio endpoint captures the requested ID but never plays or
opens a music file. No gallery dispatch or persistent save writes occur.

A future runtime owner still needs exact Title -> Extra origin, source list
identity, child lifetime and completed-draw presentation ACK. No pointer
geometry, full visual playback, or user save compatibility is claimed here.
