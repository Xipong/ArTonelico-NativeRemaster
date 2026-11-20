# Source-bound native UI consumer — integration handoff

## Delivered slice and limits

`native/at1_ui_text.hpp/.cpp` consumes the supplied ELF C-string records through the original main bitmap text renderer. It is not another translation catalogue and does not patch the ELF, pointer tables, menu outcomes, EVD commands or files on disk.

* The [canonical package](../localization/RU_OPENING.md#воспроизведение-канонического-ui-пакета) has **264** rows / **263** direct-render candidates. It adds the reviewed ID 49 caption to the **263** workbook rows covered by the original handoff below. The one printf template `SLPS_256.04:ui/cstr/0092e128` (`使用【%s】`) is retained/bound but deliberately **not substituted**: translating a format template after formatting requires a separate source-provenanced consumer.

Original handoff results (workbook-only payload):

* Actual transformed AOT CPU observer: **262 translated measurements**, **238 ordinary-only translated cache-hit draws**, 128736 bytes of original native draw packets; each asserts the translation/metric callbacks actually ran rather than silently measuring/drawing JP.
* Actual 14-label main-menu producer, native item→widget string setter, original widget→text constructor and translated draw tested hop-by-hop. Original item type/selector fields and source pointers remain unchanged. Eight original character-name selector results tested; the 238 draws also include all 19 supplied name strings.
* All 24 control-bearing direct strings are measured by original native CR/IM/SP handlers. Draw-side IM sprite rendering/texture upload is **not** validated by this observer. Six original IM descriptors and SP20 receive explicit native control/count witnesses below.
* This is **not full real-game visual acceptance**. The original handoff did not cover all menu navigation/name placement/clipping, UI reachability, source strings copied/formatted through unobserved consumers, cache misses/upload or GS pixels. Generic UI retains native character-count wrap/kinsoku; it does not claim dialogue-style word-wrap.

Original JP is unchanged on unknown source pointers, mismatched bytes, deferred format templates, unsupported controls, bad geometry, absent/declined shared heap or disabled/observe-only mode. Identical string bytes at an unrelated address do not authorize substitution.

## Exact parent API

After core/story configure and **before boot/first allocation**, configure UI with the **same font profile**:

```cpp
#include "at1_ui_text.hpp"
std::string error;
if (!ps2::at1_ui_text::configure(ui_package, actual_elf_bytes,
        ps2::at1_text::Mode::present, font, error)) {
    // Report/refuse enabled RU startup; do not silently call this successful.
}
```

A file-ELF overload is also provided; ISO-only boot should use the byte-span overload. The UI package is separate `.at1ui`, not part of dialogue `.at1ru`. Empty package path disables UI. Configuration is process-once. Parent must OR `at1_ui_text::state_requires_cold_boot()` into its cold-boot/save-state/warm-reset gate; normal in-game memory-card saves remain original.

At the **beginning** of the existing core observer, before core's inactive/heap early returns:

```cpp
if (ps2::at1_ui_text::observe(c, pc)) return true;
```

UI currently always returns false; only the existing core glyph leaf may return true. There is no global Unicode-font replacement. `required_glyphs()` returns the closed **161 owned scalars** (Russian66 + printable ASCII95); the core must admit/prewarm their tiles **before the first dialogue allocation**, including UI-only configurations. These pairs are separately checked absent from the bound original FontList. UI obtains advances via the existing public `rasterize_translated_glyph`; it does not implement another rasterizer/cache provider.

Compile/link `native/at1_ui_text.cpp`, existing core and **`native/at1_font_raster.cpp`**, C++20, existing Windows GDI link. Canonical `native/` include directory must precede private runtime mirrors in CPU tests, otherwise two distinct `#pragma once` copies of the core header cause type redefinitions. Parent owns runtime mirrors/CMake/build/launcher/package changes.

### One shared legal allocation

The module directly uses the parent's `at1_text_heap.hpp` API:

1. `configure(present)` calls `reserve_external_text_blob(UI padded immutable bytes, offset, error)` once after validation.
2. On the first exact known UI source at a real entry, it calls `ensure_external_text_blob(cpu, original_pc, error)`.
3. It resolves only `external_text_address(registered_offset, exact_size)` and verifies the copied immutable bytes/alignment before publication.

**No second pool, allocation attempt or guessed free RAM range.** The exposed `guest_blob()`/`publish()` are useful for diagnostics/controlled observers; production observe performs shared-pool publication automatically. A safe pre-initialization refusal leaves the original pointer and retries only through the parent's guarded service. Fatal partial allocator execution remains fatal; UI does not catch allocator exceptions and continue.

Whitelist exactly these pre-prologue safe points:

| Original PC | Original instruction word | Real argument |
|---|---|---|
| `0x00132af0` | `0x27bdf780` | measure: `a0` text object; `[a0]` exact source pointer |
| `0x0013233c` | `0x27bdf790` | draw: `a1` text object; `[a1]` exact source pointer |

At entry, UI has already checked source pointer+NUL-inclusive original bytes, retail GP, font binding, conservative native capacity and bounded scopes. It temporarily changes **only `[textObject]`** to the registered immutable translation pointer. The original prologue/body, controls, styles, N, typewriter/selection fields and rendering execute. Before the original epilogue restores `s0`, UI restores the original source pointer. Scope identity includes original SP, frame size, object and exact target; budget unwinds do not prematurely end scopes. Published/scoped byte or pointer drift throws and must end the session.

### Optional EVD-choice bridge

```cpp
bool ok = ps2::at1_ui_text::bind_external(
    source_generation, original_guest_pointer, original_nul_bytes,
    registered_translation_pointer, translated_nul_bytes, error);
// Revoke BEFORE source buffer reuse/free/reload:
ps2::at1_ui_text::unbind_external(source_generation);
```

The **parent source owner** authenticates generation and owns both buffers. Binding checks actual RAM readback and token/glyph/control admission. It does not infer identity from content. Dead external slots are reused; revoking an active scope is fatal. Directly published translated pointers in choice widgets are accepted by metric provenance without another source-pointer rewrite. UI does not implement `18bdd0`, alter choice return values or claim all 148 choice outcomes tested. The bridge's CPU test exercises one registered external source through the actual native measurement and revokes it.

## Copied-dialogue UI bridge (v11 source repair; real-game recheck pending)

The actual v10 diagnostic run disproved a dead-AOT-seam hypothesis. Both entry seams executed, but the startup save/load messages reached them **after native copying**, not at their ELF C-string pointers:

* Catalogue row180, original VA `0x00a40a58`, and row196, original VA `0x00a40f40`, were observed at native copy `0x00c3fc8c` and text object `0x00c3fbd8`.
* Measure return address `0x13f2f4`; draw return address `0x13e8c0`; GP `0xa7ea70`, original N26/D352. Subsequent story text used its separate core-owned translated pointer. No generic-renderer name entry was observed; the eight name-selector fixture checks are not live name acceptance.
* Unique trace: `logs/agent-runs/at-ui-v11-trace-live-3098a07f01644d849814005694d93830/kept/out/probe-evidence.zip`, `native.log`. Byte-alias fields in that diagnostic are observations only and are **not** an admission rule.

### Exact original producer and delegated seam

`unit_000F.cpp`, original `0x13ed88` (`27bdff90`), saves a 112-byte frame, saves its caller at SP+104 and retains its source `a0` in `s8/r30`. It chooses one of the five original 480-byte slots starting at `0xc3fb98`, with native text object at slot+64 and original C-string copy at slot+244. Native `0x13f2e0` (`0c0f5bd4`) calls original `strcpy` at `0x3d6f50`. Its return label `0x13f2e8` (`ae300040`) is the existing core observer immediately before `sw s0,64(s1)`.

UI now handles this **already instrumented** `13f2e8` delegation. It requires:

1. `s8` is the exact admitted non-template, non-external ELF row and its complete NUL-inclusive original still matches RAM.
2. The native fixed slot, `s0==slot+244`, full original copy, original GP/font/instruction binding, non-free native ID, current RA `13f2e8` and the real 112-byte frame match.
3. Saved caller is one of `13f3d8/13f408/13f438/13f4ac`, and its source JAL at caller-8 remains `0c04fb62` (original `13ed88`). The 234-byte native copied-source limit is preserved.

Only then does UI invoke the parent's `at1_text::present_external_dialogue`. That helper owns closed-control admission, word-layout planning, the **same checked shared pool**, the existing five derived slots, `s0` publication and proportional N255. UI never copies RU into the 234-byte original buffer, allocates another pool, changes a menu outcome or registers a mutable-buffer/content alias. Parent core must retire its previous derived slot **before** delegating to UI at `13f2e8`, not afterwards.

UI records the returned layout bytes, exact native text object/ID/selector and a fresh generation even when every address and byte repeats. It revokes the old record before another helper can overwrite that derived slot; unknown sources also revoke. A native ID/selector/pointer change expires the record, and revocation during a measure/draw scope or published layout drift is fatal. Entry/exit scopes count actual measurement/drawing without restoring an ELF pointer over the derived pointer. At `1321d4/132cd8` UI counts actual owned-glyph callbacks but leaves `r15` unchanged; the next **core** observer validates the derived tokens and writes the single advance.

The helper's supported grammar remains a real limit. Row180 contains `CRIM08SP20IM07SP80IM09SP02IM08SP04` (not CR-only). The original StoryV3 helper explicitly refused it; row196 is CR-only and already has a passing original-copy→helper→native measure/draw witness. Parent is extending the helper's **internal UI-only version4** for the source-proven IM/SP subset; wire StoryV3/compiler admission must stay closed. The current UI test requires row180 to pass native copying/measurement with every protected control preserved, so it intentionally stays RED until that parent prerequisite is present. Safe helper refusals increment UI refusals and log the reason once per source row; no fallback or control stripping is used. Fixed/non-proportional copied-dialogue support is not claimed when that helper refuses it.

A related lifetime regression was also reproduced: a popup can allocate the shared pool before the first direct UI publication, while an external EVD-choice generation is already bound. `publish()` now assigns immutable UI pointers **only to non-external rows**, preserving the external generation's separately published target. The new cold-publication regression failed on the previous loop and passed after the `!external` guard.

### Verification and staging contract

The new actual-instruction fixture first failed on the old UI with `live copied UI silently stayed Japanese`, then passed with the bridge. It executes native `strcpy`, the original `13f2ac–13f2f4` producer/store/measurement slice, original measurement/draw and the parent's real layout helper with controlled font/cache/shared-heap state. All five slots, identical-address generation renewal, pointer preservation, no double metric write, unknown-source revocation, active-scope/layout-drift termination, six identity/frame/copy/geometry refusals and observe-only non-mutation are checked. This is not another booted-game receipt.

No `at1_ui_text.hpp` API change or new direct AOT label was needed. The five injected UI guards remain exclusively in `unit_000C.cpp`; `unit_000F.cpp:13f2e8` stays delegated through its existing core hook. The instrumenter now requires that hook **before** the original store and records `delegated_copies: ["0013F2E8"]`; it refuses missing/reordered delegation. Parent SourcePartialGuard must admit this truthful receipt field and bind the changed instrumenter/UI source. Existing v10 runtime/generated output/receipts remain untouched; parent stages and validates the new runtime.

Compact evidence under `logs/agent-runs/`:

* `at1-ui-copy-red-b1e1230302f24d079b6bfbded0da061f`: original pointer-only consumer fails the authentic copy path.
* `at1-ui-copy-final-d747e2b74ac84b3b82f18ab524367441/kept/out/native-ui-text/`: passing CR-only bridge/lifetime/metric suite against the original helper, with the first warning's then-expected explicit grammar refusal.
* `at1-ui-late-publish-red-1cf00707e25a4fbab4bba6f5498715fb`: external-generation pointer reassignment RED.
* `at1-ui-copy-v4-prerequisite-3af6214c5c7e48f8b9eb613336a5b21b`: late-publication fix and prior checks pass; current strict first-warning acceptance stops at the still-version3 helper. This is **not full GREEN** for the pending internal version4.

## Source consumers established

All addresses below are retail guest VAs, not file offsets. UI record offsets are translated using actual **ELF32 PT_LOAD program headers**, in both compiler and native loader. Every original source span is rechecked against the actual exact-hash ELF and guest bytes at use; no `fileOffset + guessedDelta` lookup.

* Main-menu label table VA **`0x890b40`**, fourteen 8-byte rows, contains original label pointer + native ID4…17. `0x2bf1d0` loop selects with native IDs and writes `{type3, selector3, sourcePointer}` into the original 8-byte items at menu+1120. The bounded CPU slice executes `0x2bf1b4–0x2bf218` and traps at the known continuation, not at a fake success return.
* Actual menu widget template VA **`0x417c30`**: widget3 at +144 has native render type15. Menu updates `0x11e274 → 0x11e0ec`, jump table VA `0x9704f4`, dispatch selector3 to **`0x11e16c`**, storing item+4 into widget+24. This actual dispatch/setter is tested for all fourteen labels.
* Generic widget drawing `0x119060 → 0x1163b0 → 0x116588`; type dispatch table VA `0x968110`, type15 → `0x117164`. The type15 branch calls **`0x116510`**, which reads widget+24 and builds a native text object, then joins **`0x117638 → 0x13233c`**. The observer executes the actual constructor and common draw; the complete outer widget/render loop is source-traced, not claimed as a booted UI run.
* Character-name selector **`0x185120`** checks index<8 and returns the original pointer from VA **`0x6f2028`**. Other supplied names can be consumed directly by the common renderer if their exact source pointers reach it. No content-only aliases are registered for copies.
* Native UI/list measurements also call the same **`0x132af0`** from `0x1416e0`, `0x141968`, `0x141ca4`. Their original alignment/measurement outputs stay in the original object after temporary pointer restoration.

## Instrumentation and inverse compatibility

`tools/instrument_ui_text_units.py` accepts already text-ascii-instrumented generated output, with optional later desktop transforms. It copies only into a **fresh disjoint owned directory**. Original input and previous v9 are read-only.

New direct guards, all in `unit_000C.cpp`:

| PC | Role |
|---|---|
| `0x13233c` | draw begin, before prologue |
| `0x1324fc` | draw end, before original `s0` restore |
| `0x132af0` | measure begin, before prologue |
| `0x132c0c` | native threshold/wrap measurement advance |
| `0x132e34` | measure end, before original `s0` restore |

Existing **`0x1321d4` draw** and **`0x132cd8` normal measure** guards route through the parent core observer above; do not inject the UI call twice. UI replaces only `r15`, only when `[textObject]` and the actual current context pointer resolve to an admitted ordinary token in a live immutable target. Japanese/fullwidth glyphs keep native advance. Both normal and threshold measurement branches are covered. Advance is `floor(D × localScaleX × fontAdvance / 2400)`; gap/global scale/quad geometry remain original.

Actual text-ascii **and desktop-v9** staging passed syntax compilation and exact inverse equality. Inverse only this stage: remove `#include "at1_ui_text.hpp"\n` and the five exact `if (ps2::at1_ui_text::observe(c, 0x00……u)) return;\n` lines, then remove this stage's `at1-ui-instrumentation.json`. The resulting unit is byte-equal to its input; every non-UI file is copied unchanged. Source words, label uniqueness/first instructions, hashes, existing metric hooks, symlinks, repeat application and output overlap are checked.

Example commands (`OUT` must be a new owned retained build destination):

```sh
P=/home/xipong/agent-work-main/projects/ArTonelico-NativeRemaster
B=/home/xipong/agent-work-main/builds/ArTonelicoNative/private
PY=/home/xipong/agent-work-main/scripts/agent-python
$PY "$P/tools/compile_native_ui_text.py" \
  --elf "$B/retail-files/SLPS_256.04" \
  --catalog "$B/localization/ru-opening/delivery/basic-ui-ru.source-bound.json" \
  --add-viola-caption \
  --output "$OUT/basic-ui.at1ui" --report "$OUT/basic-ui-report.json"
$PY "$P/tools/instrument_ui_text_units.py" snapshot \
  --input "$B/generated/retail-2f0a3fe2-text-ascii" \
  --elf "$B/retail-files/SLPS_256.04" --binding "$OUT/ui-input.json"
$PY "$P/tools/instrument_ui_text_units.py" apply \
  --input "$B/generated/retail-2f0a3fe2-text-ascii" \
  --elf "$B/retail-files/SLPS_256.04" --binding "$OUT/ui-input.json" \
  --output "$OUT/generated-ui"
```

## IM/SP source evidence for the parent's story planner

Original IM handler **`0x133304–0x1334e4`**:

* `0x133304` parses two hex digits via `0x130b94`; table at **`0x58dfc8`** supplies descriptor pointer.
* Width = `(signed16(desc+10)<<4) × localScaleX /100`; height likewise from `desc+12` and localScaleY. These are native 1/16-pixel fixed units, **not a 24px glyph advance**.
* Measure branch **`0x133488–0x1334c8`** updates current line max height with `V+height`, penX with `G+width`.
* Draw branch **`0x13336c–0x133480`** applies native global scales, invokes original sprite draw **`0x114ccc`**, preserves native alpha/vertical alignment and applies scaled gap. Do not rasterize these icons as ordinary text. The later [PC prompt slice](native-pc-input-prompts.md) replaces only authenticated source `0xa368e0` IM00/01 with native GS keycap/controller geometry at `0x133400`; measurement and the original gap/count continuation remain intact.
* **`0x1334c8–0x1334e4`** increments **`context+52` by `floor(locallyScaledIconWidth/D)`** in both modes. It does **not** increment ordinary total **`context+48`**. This path bypasses both ordinary metric hooks `1321d4/132cd8` (and `132c0c`). Native control-consumed length remains4. IM itself does not take the ordinary wrap branch; its column contribution influences later ordinary characters.

Actual ELF descriptors, measured with D352 and 100% local scale:

| IM | Descriptor VA | Width fixed | Height fixed | Column increment |
|---|---|---|---|---|
| 00 | `0x413430` | 320 | 352 | 0 |
| 03 | `0x4134a8` | 320 | 352 | 0 |
| 04 | `0x4134d0` | 320 | 352 | 0 |
| 07 | `0x4144b0` | 1936 | 352 | 5 |
| 08 | `0x4144c4` | 176 | 352 | 0 |
| 09 | `0x4144d8` | 176 | 352 | 0 |

The AOT test explicitly preserves a pre-existing ordinary total7 and column2 and checks those exact increments, height and width; ordinary metric callback count remains unchanged. **Treating every IM as one ordinary glyph is wrong.**

SP handler **`0x1332e4–0x133304`** parses hex2 and adds the integer directly to penX. `SP20` adds **32 fixed units**; neither count48 nor count52 changes. Actual native test verifies consumed4, initialX10→42 and unchanged counts. CR/IM/SP bytes and order are preserved exactly by compiler/native admission. VB/CS/scale/F/# are not admitted by this UI compiler/parser; their story handling stays with the parent.

## Verification receipt and remaining parent gate

Original focused run: **2 test methods PASS**, including six native package refusals, source/compiler negatives, 262 native RU measures, 238 full ordinary cache-hit draw loops, fourteen original menu item→widget→text→draw paths, eight name lookups, IM6/SP1, external binding/revocation, original source preservation, text-ascii/v9 exact inverse+syntax. Native font metrics/cache residency/packet context and published heap base are **controlled**. Unknown native callees, MMIO, VU controls, scheduler, allocator and unimplemented shared-heap boundaries throw; there are no successful native-consumer stubs.

Receipt directory:

```
/home/xipong/agent-work-main/logs/agent-runs/
  at1-ui-handoff-2f3b3a3c006e4db79060fa959f1f92f0/kept/out/native-ui-text/
    basic-ui.at1ui, compile-receipt.json, cpu-result.txt,
    source-receipt.json, v9-compatibility.json, native-refusals.json
```

Historical workbook-only package in that receipt: **18372 bytes**, SHA-256 **`ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e`**. Payload has source binding/schema/byte validation, not an author-signature/authentication claim. The test links `at1_font_raster.cpp`; actual GDI equivalence is separate evidence.

Run the current canonical-package checks from project cwd through `agent-storage`. The separate historical desktop-v9 test requires that generated fixture; if it is absent, the original v9 receipt above remains historical evidence only.

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-ui \
  --keep out/native-ui-text/cpu-result.txt \
  --keep out/native-ui-text/source-receipt.json \
  --keep out/native-ui-text/compile-receipt.json \
  --keep out/native-ui-text/native-refusals.json -- \
/home/xipong/agent-work-main/scripts/agent-python tests/test_native_ui_text.py
```

Parent still owns shared allocator's real-game larger-pool syscall repair, safe-point whitelist, glyph service activation, UI-first observer composition, runtime/header mirrors, build/launcher/package and actual game acceptance. No real game was launched here; previous v9, ISO, HD pack and original source files were not written.
