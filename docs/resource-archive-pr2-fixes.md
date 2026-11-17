# Resource SOURCE/PLAYER archive fixes

The SOURCE exporter includes the existing `third_party` source subtree, using
the same suffix, generated-code, symlink and private/binary exclusions as other
project source roots. The focused exporter test supplies invented IRX dependency
sources and a license and confirms their presence in the verified ZIP. Invented
generated AOT, IRX and ELF bytes remain excluded.

The PLAYER resource transform receipt expects 27 hooks, matching the current
producer, rather than the stale count of 13. Audio retains its existing count
of 37. No archived code is imported or executed to select this policy.
Historical resource receipts containing only 13 hooks no longer pass this
current resource-transform policy; this patch does not promise general legacy
PLAYER compatibility. Unrelated source-helper compatibility remains unchanged.

`test_resource_archive_hook_count.py` evaluates the actual repository producer
hook expression using its current literal metadata, then exercises the actual
archive verifier condition. Removing each hook is refused even after computing
a replacement receipt digest. Other receipt checks and the audio count are
covered separately. This is an isolated verifier-condition test, not a complete
resource PLAYER export or proof of runtime hooks. Cardinality alone does not
detect a same-count substituted hook key; this patch does not claim otherwise.

These targeted changes do not replace the latest helper dependency closures,
centralized input inventories, UTF-8/font bindings or DDS implementation. PR #2
startup evidence belongs to its old tree, not to this integration.
