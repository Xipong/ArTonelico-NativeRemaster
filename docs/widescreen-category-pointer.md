# Packet-proven wide category clicks

Wide Items category clicks are admitted only after all eight original highlight
rows were captured and their actual cap/fill/cap endpoints matched the same
centered composition as the visible strip. Each row consumes its witness once; each part must emit exactly two endpoints.
An extra write saturates the bounded counter at three and fails closed.
A partial or failed row makes the entire draw unproven, even if later rows emit
valid packets. Repeated endpoints cannot replace a missing row capture.

The EE-owned witness uses three endpoint pairs (36 bytes), without allocation.
It clears on category begin, each consume, and new host frame. The complete
source capture still validates descriptors, the settled native animation state,
selector flags, exact draw chain, eight unique tabs and immutable native state.

The completed boolean is copied into the submitted frame. Successful render
ACK and matching actual GS aspect are required separately; requested wide mode
alone is insufficient. Source keyboard ownership does not depend on the pointer
proof. The eight tabs use the same normalized safe UI viewport as the list.
The original category setter/getter owns selection and native list rebuilding;
the host does not rewrite ItemID or manufacture a confirmation pulse.

## Focused checks

- Actual highlight producers: complete/duplicate/wrong/overlapping/legacy and
  sealed-frame witness checks, alongside all category rendering cases.
- `test_wide_items_category_desktop.py`: original draw/capture, production
  coordinator, submitted ACK and original kernel category selector/getter.
  Seven target tabs, empty/nonempty inventory, unproven/partial packets, failed
  ACK, wrong actual aspect, stale viewport, and repeated list-plus-tab captures.
- Existing 4:3 source lifecycle and list click/wheel scenarios are retained in
  the composed fixture. These CPU checks are not GPU or full-game visual QA.

Use `CXX`, `AT1_ELF`, `AT1_SYSTEM_MENU_GENERATED` (canonical raw AOT), and
`AT1_WIDE_GENERATED` (canonical text-stage AOT). Optional
`AT1_SYSTEM_MENU_SANITIZE=1` enables ASan/UBSan. LeakSanitizer may need disabling
under ptrace; that does not constitute a leak check. No private retail data,
game build, framebuffer claim or performance measurement accompanies this work.
