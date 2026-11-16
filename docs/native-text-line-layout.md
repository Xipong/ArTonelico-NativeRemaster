# Native text line metrics

The original common text measurement owner `0x132af0` still parses controls,
chooses glyph advances, wraps lines and runs the existing JP/RU observers.
Its final line-array reduction, `0x132d70..0x132e24`, now has a native C++
implementation. This is a runtime consumer, not an unused text API: the UI AOT
stage calls it at the original reduction entry and rejoins the original tail.

For each admitted line the reducer removes the trailing horizontal gap,
updates maximum width, supplies the default scaled height for empty lines,
and accumulates total height. The original tail publishes line count and
clears the measurement marker; the original epilogue and UI end observers run.
It does not change fonts, text, line breaks or any menu outcome.

Admission is bounded to the original twenty-line arrays and canonical RAM.
Unknown state, watch instrumentation, patched source or insufficient original
instruction budget leaves the complete operation to the unchanged AOT. No
persistent native state is introduced, so reset and quick-save formats do not
change. Native completion preserves the original guest registers and virtual
cycle charge; that boundary is a compatibility adapter, not a claim that the
entire text engine has been ported.

`instrument_ui_text_units.py` pins the complete original reduction body before
injection. Its exact inverse restores the source bytes; duplicate injection
and altered source are refused. The new header participates in the canonical
native/runtime mirror, Windows staging, generated module receipt and SOURCE
export inventories. Existing upper text observers remain unchanged.

Verification uses the actual generated AOT and actual production transform,
not an independent reconstruction as the sole oracle. Full CPU and RAM state
are compared, including fallback and scheduling boundaries. This is CPU
contract verification, not a Windows PLAYER or booted-game visual acceptance.
No FPS improvement or correction of a previously observed font mismatch is
claimed.

Verification result: **884 cases, 5,636 checks, 263 native reductions** under
ASan/UBSan. The fixture compares all 32 MiB of RAM and the complete CPU at each
return/yield, including negative budgets, resume fallback, signed multiplication
overflow, zero default height and wrapped 16-bit totals. Twelve invalid-state
cases verify refusal without mutation. The source-inventory build regressions
passed **34 tests**; the three selected SOURCE/PLAYER inventory fixtures passed
with **33 subtests**. These are synthetic exporter/compiler boundaries, not a
completed Windows executable build. An initial exporter invocation lacked its
required temporary-run-directory setting; the configured rerun passed.
