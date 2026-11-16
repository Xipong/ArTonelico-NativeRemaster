# Ar tonelico native text consumers

Use when implementing/debugging text lookup, control lowering, native System widgets or localization boot wiring. Ordinary workbook edits use the established pipeline in [Ar tonelico](ar-tonelico.md); they do not require repeating this investigation.

## Copied UI strings

If a loaded ELF catalog produces no matches, trace actual measure/draw calls before widening admission. Record the text pointer, owning object, caller/return address and original bytes; follow native copies to source pointer and destination slot. A renderer may receive a slot-buffer address, not the ELF C-string address. Byte equality locates candidates but duplicate strings prevent authorizing substitution from it alone. Bind source identity, copy seam, destination ownership and lifetime; an alias does not prove safe replacement or rendering.

## Native control semantics

Use the retail classifier/handler, not the apparent token name. In this build `CS30` is not `SC30`: it produces two original ordinary missing-glyph positions. `1X` resets local scale to100%, not a line break. IM icon width contributes `floor(width/D)` columns, no ordinary count and no immediate wrap. Preserve behavior during lowering/wrapping. Exact grammar/evidence belong in project `native/at1_story_controls.*` and `docs/native-ui-text-consumer.md`, not generic stripping of controls or treating every two-byte token as CR.

For new native System widgets, lower printable host ASCII to verified original bank-0 fullwidth CP932 pairs. Classifier `132fec` may return ordinary/-1 for `PC`, but lookup `13153c` returns glyph index -1 and bitmap-copy leaf `131440` then reads before the font bank. All 95 printable characters have supported fullwidth/Japanese-typography equivalents in this bound FontList; Cyrillic in `Настройки ПК` does not. Retain an original-font fallback independent of optional translation configuration.

Test the classifier and lookup/cache-copy boundary, not only widget construction or mocked draw. Type-15 widget `+20` controls glyph pixel size (default18), `+16` low byte controls N, and `+28` RGB uses PS2 modulation (128 neutral, not255). Bound visible glyph count as well as buffer bytes and retain original global-fade alpha.

## Boot-source integration

When adding a data container, follow the host→text-bootstrap call as well as loader/CDVD. Direct ELF with an open logical disc is disc-backed for localization: pass the same loaded ELF span and actual RPK reader to Core, UI and names, not an empty ISO-only ELF buffer or legacy extracted directory. Preserve the explicit legacy ELF-only extracted-source route and ELF/RPK/read-failure refusals.

Exercise the source-extracted production bootstrap call. A direct API fixture supplied with the right source kind can miss a stale public caller; successful Japanese boot does not exercise this opt-in localization branch.

## Large-source hashing

If full-source SHA-256 is CPU-bound on Windows, use bounded streaming through Windows CNG (`BCryptHashData`, linked with `bcrypt`) rather than weakening binding or trusting path/size/mtime. Compare with a portable digest at padding/block and reader-chunk boundaries and test reader failure followed by clean retry.

Measure the actual player reader separately from fixture I/O: extracted data through UNC may dominate elapsed time even when the same ISO bytes hash quickly.
