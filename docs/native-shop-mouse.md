# Shop list mouse browsing

CPU/source acceptance only. Live-game and GPU acceptance remain separate.

Only original Shop phases 3 (buy list) and 10 (sell list) are eligible. A row
click runs the original bounded `142f00 -> 11f31c` selector setter, then a
single caller-bound `11e870` confirm read. The original `2dc1f0` / `2dcc9c`
consumer maps the selected item and enters phase 4 / 11. This adapter never
writes currency/inventory, selects a quantity, or accepts the transaction.
Those later screens and nested modals revoke the browsing surface.

Shop is not the Items grid. Original mode 5 uses template `429510`, five
271x44 type-11 rows, 54-pixel pitch, descriptors 72..76. The current highlight
is captured after the original type-11 producer at `11715c`, whose parameter
block is SP+272. This is distinct from type-14 SP+416 (and from Items type25).
The fixed records for all visible rows are validated against that actually
rendered reference origin. Only fully opaque, settled, unscaled 4:3 geometry
is admitted. Wide stays keyboard-only.

The source framework ledger supplies owner, native stack, generation, scope,
phase and Shop identity. Presentation uses the existing immutable producer
mailbox and successful matching ACK, with focus, viewport and frame checks.
Native input takes priority. Release/phase/mapping/customization/eligibility
changes invalidate queued actions; wheel navigation never arms confirmation.
The fixed template span is independently bounds-checked, including short RAM.

Tests use an explicitly supplied hash-pinned private retail ELF/AOT, never
bundled assets. `test_shop_browsing_source.py` executes 7056 original
selection/scroll/confirm/cancel scenarios. `test_shop_pointer.py` exercises the
production bridge with original type11 arithmetic and original browse handlers;
its nine-patch packet output is an explicit boundary, not a GPU visual claim.
`test_shop_desktop.py` adds production framework lifetime, full original
142338 list traversal, presentation ACK, kernel setter and original consumer.
No user saves are opened or modified. These CPU tests do not claim live
Windows gameplay, complete Shop rendering, or completed purchase/sale effects.

The combined acceptance also checks repeated identical ACKs, wheel cancellation
of a queued click, native cancel priority, expired frames, viewport changes,
wide admission refusal and an unknown nested modal. The checked setter has
50 whole-CPU ABI cases, 10 no-side-effect refusals and 4 fatal partial-execution
cases. Its original 5-row call graph retains the native scheduler/budget rules;
there is no guest budget refill, interrupt shielding or pretend RAM rollback.

Run with `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED` pointing to the exact private
retail inputs, `CXX='g++ -mavx2'`, `ASAN_OPTIONS=detect_leaks=0`, then execute the
three `tests/test_shop_*.py` scripts. LeakSanitizer is disabled for the ptrace
runner; AddressSanitizer and UndefinedBehaviorSanitizer remain enabled.
