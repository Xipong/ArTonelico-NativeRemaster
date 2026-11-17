# Read-only source RAM boundary

SourceRamView consolidates only the identical coordinator and Title adapter read contracts. It owns a const byte span, has no CPU, native input, renderer, writable memory, or lease API, and provides little-endian u16/u32 reads plus the original domain predicate. It is source-specific, not a general-purpose safe span wrapper.

Nonzero addresses, the 32 MiB source domain, span-size check ordering, unsigned arithmetic, and failed-read sentinels (0xffff / 0xffffffff) are preserved exactly. In particular the range predicate retains its existing uint64 addition semantics; this refactor does not silently strengthen it. Read methods accept uint32 addresses and test the full read width before indexing. Zero-length and extreme predicate inputs are covered by differential tests.

The selector/popup observer has a different contract: a 32-bit span domain, address zero permitted, and prevalidated direct reads. It deliberately remains separate. Art scratchpad packet-domain selection is also unchanged.

Coordinator and Title retain their existing local function signatures and delegate to the view. All callers, source predicates, observation/ACK distinction and evaluation ordering remain unchanged. The historical art-body extraction test explicitly includes the new dependency. The new header is included in the central source inventory and ordered receipt golden profiles; no prior source entry is removed or reordered.

The standalone test compares 6,664 boundary/read observations against frozen original helpers, including truncation, endian data, domain edges, sentinels, UINT32/UINT64 extremes and zero-length ranges and observing subsequent backing-span updates without caching. Title's existing frozen observer differential, shared original-handler regressions and historical art writer/projector remain required.
