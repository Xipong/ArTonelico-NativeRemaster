# Title-to-Extra source observation

The coordinator's existing Extra-parent scope validation now delegates to `observe_title_extra_scope` in the Title source adapter. Its explicit inputs are a const source-memory span, the existing TitleSourceContext metadata and the candidate child-entry stack. It returns only the original source scope value (or zero), never a native input lease.

The exact source chain, pending-child requirement, minimum framework depth, return addresses, callback/stage descriptors, enabled Extra flag, signed Load availability, compact action map and selected Extra row are unchanged. The differing Title root and pending-child observations remain separate functions: they are not merged into a broader common predicate. Generation, owner selection, draw evidence and presentation acceptance remain in the coordinator.

The frozen old function body is tested independently using the original reader helpers. A differential fixture exercises availability combinations, every selector flag, source-object and parent-frame byte mutations, span truncation, context and entry changes. The existing actual source-handler, child suspension and fresh-ACK regressions remain required. All coordinator implementation outside this one wrapper is unchanged, and no staging inventory or supported input behavior is added.
