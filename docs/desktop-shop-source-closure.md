# Desktop Shop dependency closure

The source-bound desktop Coordinator owns Shop list, quantity and confirmation
bridges regardless of whether Recipe instrumentation is enabled. Its header
unconditionally includes `at1_shop_pointer.hpp`, and the runtime CMake source
list includes `at1_shop_pointer.cpp`. The desktop and mandatory menu-keyboard
receipt profiles must therefore bind both files without relying on a later
optional Recipe stage.

The Shop pair is appended to the desktop producer and staged inventories. The
Recipe inventory retains its previous exact order and contents, without adding
duplicates. EVD-only and battle module profiles do not change. This changes
current adapter dependency validation, not input admission or game semantics.
Historical package provenance rules and PLAYER schemas are not changed.

The regression stages actual canonical desktop files, invokes the production
validator without Recipe, and checks missing and tampered Shop files for both
pointer and menu-keyboard modes. A separate tiny executable compiles and links
the three real Shop bridge constructors using only staged headers and source
files. This is targeted dependency/link coverage, not a complete Windows build
or gameplay acceptance test. A complete checked-in tree already containing the
Shop pair was not shown to fail; the defect was the incomplete profile gate.
