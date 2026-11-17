# Equipment keyboard ownership

The native Equipment entry selected by main-menu ID6 now owns the host keyboard
navigation policy independently of any mouse surface. This does not implement
mouse equipment selection or replace native equipment logic.

## Source contract

The exact retail dispatcher calls `310588` from `2bf39c`, returning at `2bf3a4`.
The original constructor allocates a 100368-byte frame and initializes its native
framework. Only that observed entry, its completed initialization at `3105ec`,
and the matching original return at `310604` establish/retire an equipment birth.
The object must retain its four original callbacks, eight initializer/update
pairs, self pointer and valid current stage/recursion depth.

Actual `13cc38` / `13cd68` framework entries and returns form a bounded LIFO
ledger. An unknown nested modal cannot inherit the parent's keyboard lease;
returning to the parent requires another acknowledged native draw. The equipment
renderer `30dafc` / `30dc90`, exact framework return address `13cd50`, source
object and stack witnesses identify that completed draw. Only its immutable
presentation acknowledgement grants navigation. Focus/context loss, source
mutation, failed presentation, reset and native return revoke it.

The new `menu_keyboard` transform is automatically composed after desktop and
optional recipe hooks. It inverts/replays only recognized upstream edits and
pins all three complete source units, plus the complete ELF and original hook
words. It changes neither original instructions nor pad RAM and exposes no
synthetic confirmation or guessed pointer geometry.

## Verification limits

Focused CPU fixtures execute the actual equipment widget call at `2c2178` into
the original shared selector `11e830` for confirm/cancel, while the production
coordinator supplies source ownership. They cover 120 advancing frames,
unknown nested modal entry/return, fresh-ACK requirements, focus interruption,
callback mutation and native exit. Full equipment initialization, selecting and
equipping a real inventory item, rendering pixels and a complete playthrough are
not claimed by these tests. Other submenu owners are still separate work.
