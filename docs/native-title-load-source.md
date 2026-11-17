# Title-to-Load source boundary

The existing Title Load-origin validator is now a read-only source observation with an explicit `TitleLoadSourceContext`: menu depth, framework depth and one framework witness. This differs intentionally from Title root and Extra-parent observations. No session-ready, child-pending, timeout, availability or popup predicate is added to the Load path.

The original source frame/return chain, callbacks, stage table, action field and selected-row map checks are preserved, in the same order. Scope zero still denotes rejection. The coordinator remains responsible for its generation, owner, lifetime, draw evidence and ACK handling. The observation neither loads a save nor grants input.

A separate frozen legacy body and original read helpers provide differential coverage across source bytes, all 65,536 selection values, action-map values, truncated spans, context fields and entry-stack boundaries. Positive controls are restored before negative-context cases. Actual shared Load/Title/Extra handlers remain part of the regression gate. The complete coordinator outside `title_load_scope` is byte-identical to its parent.
