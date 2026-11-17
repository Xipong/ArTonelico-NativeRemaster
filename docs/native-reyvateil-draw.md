# Reyvateil draw ownership prerequisite

`test_reyvateil_draw.py` pins the private retail AOT unit and executes the complete
original draw callback `2D4928..2D4B7C`, including its 64-byte stack frame and return.
Only authored adapters and assertions are published; no game assets or generated
original instructions are included.

The 162 cases cover six stage values, three held-button masks, three selected
ordinals and three level values. They verify:

- the background wrapper is called first, returning to `2D494C`;
- Square suppresses the later overlay only in stages 3 and 5;
- root stage 0 continues to draw its overlay even while Square is held;
- the visible path preserves the complete ordered calls to heading, actor panel,
  label, statistic helpers, templates, both popups and the final list;
- the hidden path does not perform the later template writes;
- selected ordinals still map to actor IDs 1, 2 and 7 in the stat call;
- original stack and callee-saved registers are restored on both paths.

The fixture supplies synthetic writable template buffers and captures renderer,
actor-stat and local-helper endpoints. It does not execute a constructor, decode
portrait resources, submit packets, establish image visibility or grant a keyboard
lease. Stage/level combinations are branch coverage, not assertions of reachable
retail states. ASan and UBSan are enabled; no game build is needed.

This distinction matters for the upcoming runtime owner: a shared callback-end
address alone cannot prove an overlay was drawn, and Gallery's Square handling
cannot be copied to this screen. Requested/current portrait identity and completed
image rendering still need separate source-bound witnesses.

The earlier availability test also exposes a separate limit: labels are compacted,
but the root update uses fixed ordinal-to-actor mapping. Any native owner must reject
non-prefix sparse layouts rather than silently reassign actor IDs. Neither test
changes that original behavior or modifies unlock flags or saves.
