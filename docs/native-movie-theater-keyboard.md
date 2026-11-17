# Source-bound Movie Theater keyboard

Movie Theater receives a separate desktop keyboard lease, not its hidden Extra
parent's lease and not Music Hall's lease. Mouse geometry is not invented.

Admission requires Title → Extra row 5 → `2D7034`, return `2D434C`, the exact
4000-byte wrapper, parent stack/scope and original one-stage callback descriptor.
The 23-row availability compaction retains index zero unconditionally. At the
initializer completion, the exact compacted indices, displayed label pointers,
movie IDs, music IDs and auxiliary sound IDs are cached. Changed identities
require reinitialization and a new presentation; no hashed map or ordinal-to-ID
shortcut is used. The actual style-7 constructor selects template `434CA0`, ten
visible rows, one column and the label buffer at owner+3328.

Only the complete original draw `2D6D64 → 2D6DB0` followed by a matching presented
ACK grants navigation. Focus loss, failed/partial presentation, source changes,
unrecognized nested frameworks and teardown revoke ownership. Keyboard-only
ownership works independently of aspect fallback; no new widescreen mouse area
is enabled.

## Media ownership

At `2D6F30`, a Confirm result suspends the list before any native media call.
During playback the hidden list cannot acquire input even if its draw callbacks
are replayed. Only the exact callback return at `2D7018` clears that suspension;
the list must then obtain a fresh complete draw/ACK. Cancel and ordinary movement
keep their original behavior. Forged returns cannot restore the lease.

The focused fixture runs the actual instrumented update for neutral, Up, Down,
Confirm and Cancel in both aspect modes. Each capture-only movie endpoint checks
that the list's owner and keyboard lease have already been revoked. The earlier
390-case source/command regression and all shared owner tests remain enabled.

Tests neither decode nor play media, and do not mutate saves or unlock flags.
This does not add new in-video pause/seek/stop controls or certify live playback;
it isolates the list while original playback runs. Full game acceptance remains
separate from these focused source/native tests.
