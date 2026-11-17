# Native input takes priority over queued pointer actions

The coordinator now discards queued pointer work when the original EVD selector
or the Items target, Items confirmation, or Shop confirmation update observes
native pressed/held input. This prevents a queued mouse activation from replacing
Cancel or replaying in a subsequent neutral update. Existing exact source PCs,
owner/stack/phase guards, presentation freshness, and post-staging native-priority
checks remain unchanged. No global guest pad input is manufactured or cleared.

The four narrow changes come from PR #2, adapted to the current coordinator
rather than replacing it with the older branch. The original-consumer fixtures
exercise both pressed and held input followed by a neutral update. The initial
shared fixture also publishes the real host environment required by the current
PointerBridge; the production context admission is not bypassed.

The Items effect endpoints remain captured. Shop confirmation tests stop before
transaction initialization; no inventory transaction or user save is performed.
This is focused input arbitration coverage, not whole-game acceptance.
