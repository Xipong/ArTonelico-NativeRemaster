# Explicit title source-observation interface

`observe_title_source(read_only_memory, TitleSourceContext)` isolates the existing title binding predicates from the coordinator. The source-specific context contains title object/entry identity, readiness/child-pending state, menu/framework depth, and one copied framework witness. Its result contains only observed object identity, scope and immutable phase/availability bits.

This is a source adapter, not a PC UI API. It contains the existing pinned callback/stage addresses and source layout. It cannot access Coordinator, CPU registers, mutable memory, transport, input callbacks, rendering, generation counters or presentation acknowledgements. It cannot grant an input lease. The coordinator supplies the context, maps a successful observation into the existing binding with its existing generation, and applies the unchanged lifetime/draw/ACK rules elsewhere.

All original guards remain: frame shape and return chain, stage/timeout, root callback and stage tables, dynamic Load/Extra availability, selector dimensions/flags/enabled cells, count and compacted action map. Rejected observations remain empty. No screen or input path is newly admitted.

The standalone ASan/UBSan fixture compares the extracted function to the frozen original binding body and independently frozen memory reads. It checks signed availability combinations, dynamic maps, every single-bit mutation across the source object, all 65,536 selector flag values, truncated memory views and malformed context identities/depths. Existing shared actual-source tests exercise the coordinator integration. Both runtime/source copies and staging/receipt inventories are checked. No new translation unit is introduced.
