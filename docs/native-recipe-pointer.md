# Source-bound crafting recipe coordinate bridge

## Delivered scope

`native/at1_recipe_pointer.hpp/.cpp` is a **new, default-inert recipe component**, separate from the existing main-menu/crafting-entry module. It identifies a recipe row under the pointer, requests the **original scrolling setter**, and admits a one-shot confirm operand only after the **original selected-recipe consumer** has synchronized that same recipe ID. It does not write guest RAM, manufacture a native return, execute crafting, or replace the main menu.

The exact source chain is closed for **settled native list modes 3/4**, ordinary recipe IDs `0..565`, wholly visible native frame rectangles, and the registered recipe stage. Sentinel `566`, other list modes, interpolation/opening/closing, fractional origins, offscreen/clipped cells, changed mapping/eligibility/template, stale presentation, foreign owner/caller, and unobserved lifetime fail closed.

**Source-integrated into `at1_desktop_pointer::Coordinator`.** The desktop path now services coordinate recipe clicks through a narrow checked kernel setter, original recipe mapping, and original selector. Standalone instrumentation remains default-inert. `--desktop-modal` authenticates the complete overlapping pointer/dialogue transforms before adding recipe seams; its receipt says `original_setter_adapter_required: false`. This is source/CPU-only acceptance, not an installed Windows game acceptance. Parent-owned staging/build requirements are listed below.

Exact retail binding:

- ELF SHA256: `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
- Private ELF: `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/retail-files/SLPS_256.04`.
- Private AOT: `generated/retail-2f0a3fe2-text-ascii/unit_0005.cpp`, `unit_0006.cpp`, `unit_0007.cpp`, `unit_0008.cpp`, `unit_0010.cpp`, `unit_0022.cpp`, `unit_0075.cpp`, `unit_0084.cpp`, `unit_0085.cpp`, `unit_0086.cpp`.
- Checked file-backed VA mapping: `file offset = VA - 0xff000`.
- Full ELF digest, five complete changed AOT unit digests, and original instruction words are checked by `tools/instrument_recipe_pointer_units.py`. The bridge constructor needs the independently computed hash of the actual loaded boot ELF, not a configured label. It additionally checks live guest state on capture and consumption.

No proprietary source/assets are stored in these new project files. Private extracted source slices and generated copies exist only inside the storage wrapper's owned temporary run.

## 1. The post-offset recipe cell geometry

Let `R` be the actual allocation from `0x31741c`, `L=R+2400`, `G=L+16`.

The exact draw route is:

```text
312c48 callback
  -> 31adf4(output, L), return 312cb8
     -> 142730(output, G), return 31ae04
        -> 142338(output, G), return 14278c
           -> 1163b0 / 116588(type25) / 117d6c
              -> 123bd8(frame primitive), return 117e68
```

`0x142338` does **not** use the main-menu `0x2bec78` cell bbox. Modes 3/4 use these original six-word table rows at `0x58f058 + 24*mode`:

| Mode | Template | Visible slots | First row record | Records per row | Scroll record | First highlight record |
|---|---|---|---|---|---|---|
| 3 | `0x4207b0` | 10 | 4 | 4 | 6 | 46 |
| 4 | `0x41f070` | 10 | 4 | 5 | 6 | 56 |

The highlight frame records are **native type25**, x offset `-7`, y offset `18 + 24*i`, width `273`, height `20`. Their renderer atlas references are the original `0x411480 / 0x4114d0 / 0x411520` variants; live height and zero atlas x/y offsets are checked.

Important distinction: ordinary rendering draws the **current highlight**, not ten visible highlight rectangles. The component observes the current highlight **after the original renderer has constructed and consumed its final frame primitive**, then derives other cell frame rectangles from the corresponding original native frame records and that same observed origin. It does not claim that hidden highlight frames were rendered. A screenshot or a guessed row grid is not evidence for this contract.

At **PRE `0x117e68`**, after `0x123bd8` returns:

- `sp` is the `0x116588` draw stack, and `r21` is the original template record;
- `[sp+2216] == 0x1163f4`, `[sp+2232] == G`, `[sp+2256] == 0x1425fc` identify this recipe-list tail renderer, not another shared type25 draw;
- final primitive is at `sp+1696`;
- primitive x = `u32[G+2228] + 16*s16[record+4]`;
- primitive y = `u32[G+2232] + 16*s16[record+6]`;
- primitive width = `273*16`, native atlas height = `20`, low flags = `5`.

Native UI coordinates remove the original GS fixed-point origin: `x/16 - 1728`, `y/16 - 1824`. For the original settled `(34,100)` list origin, the half-open cell frame is:

```text
[27,300) × [118+24*i,138+24*i)
```

There are genuine four-pixel vertical gaps. They are misses, not stretched cells. Capture requires integer-aligned settled origins, full opacity, no native interpolation/position animation, and every admitted cell inside `640×448`. The frame is a bounding rectangle, not an alpha mask.

At **PRE `0x142704`**, `r17=G`, the complete original list draw has returned from its children. The saved chain must contain `14278c / 31ae04 / 312cb8` at `sp+64 / sp+96 / sp+112`. Only then can `finish_draw` return a snapshot. The current highlight must have been observed. Parent publishes an immutable copy only when that native frame is actually presented, and invalidates it on focus/modal/viewport/presentation changes. Unproven widescreen or other render transforms are outside this native-640×448 contract.

## 2. Scrolling, filtering, and the correct selected-ID consumer

These are different native fields, not EVD aliases:

| Meaning | Actual consumer |
|---|---|
| Current filtered ordinal | `s16[G+1088] == s16[R+3504]` |
| Native scroll origin | `s16[G+1092]` |
| Render scroll cache | `u32[G+2144]`, copied by `0x142294` and original setter |
| Visible slot i -> filtered ordinal | `i + G+2144`, `0x142394` |
| Actual recipe IDs | `s16[L+20416+2*ordinal] == s16[R+22816+2*ordinal]` |
| Eligibility source | `s16[L+21552+2*ordinal]` |
| Actual selector bitmap | `G+58+ordinal`: 1 selectable-only; 3 selectable and confirmable |
| Chosen recipe consumed downstream | `s16[R+0x28000+28810]` |

`0x31bf00 -> 0x31b8e8` builds the native filtered list, then `0x142ca8` binds it and `0x142ee4` projects eligibility into 1/3 selector bytes. The bridge freezes the **whole actual ID/eligibility/bitmap list**, the used native customization storage bytes, count, filter fields, scroll/cache, and relevant geometry. It never invents a filter, adds a missing recipe, or derives IDs from row ordinals. `G+28` is the native customization count from `L+6`, **not** the template's records-per-row field `G+20`.

At `0x142338`, native customization storage is `G+36 == L+2304`; the original visible row consumer uses:

```text
L+2304 + 8 * G+28 * (visible_slot + cached_scroll)
```

The CPU witness exercises this actual expression for regular and scrolled lists.

### Why a shared-selector focus hook is too late

`0x313100` reaches **`0x3132e8` before it calls `0x31add8 -> 0x142294 -> 0x11e830`**. At `0x3132e8`, `r15` already holds the filtered ordinal; original code maps it through `R+22816`, writes `R+0x28000+28810`, and refreshes dependent controls. Merely changing current focus at `0x11e830` can accept a different ordinal while leaving the previously selected recipe ID in the downstream consumer.

The coordinate request must therefore be serviced at **PRE `0x3132e8`, with `r19=R`**:

1. `Bridge::handle` revalidates the presented snapshot and returns `Action{ordinal, recipe_id, setter_pc=0x142f00, widget=G}`. This is an intent, not a guest mutation.
2. The parent CPU continuation adapter executes **original `0x142f00(G,ordinal)`**. It updates current, calls original `0x11f31c`, preserves/clamps scroll, copies the render cache and rebuilds the highlight flags. A single halfword write is not equivalent.
3. Refresh **the latched `r15` from signed `G+1088`** before resuming the original instruction at `0x3132e8`. Preserve the original continuation/registers and native budget/yield semantics around the setter call. Do not replace this with a synchronous dispatch that loses a suspended CPU frame.
4. Execute the original recipe-ID mapping and selector. The native witness proves that clicking visible row1 at scroll4 selects filtered ordinal5 and passes actual recipe10, not prior recipe104.

The runtime experiment now supplies `ps2::kernel::set_recipe_pointer_focus(Cpu&, continuation, owner, ordinal, recipe_id)` in `runtime/src/kernel.cpp`, declared by the new `runtime/include/ps2/recipe_pointer_setter.hpp`. It is **not** a general guest-call API and does not reuse or relax `allocate_text_blob`.

The settled `313100 -> 3132e8` route has no guaranteed natural setter call to consume a queued ordinal. The checked adapter therefore executes exactly original `142f00 -> 11f31c` with a **pre-existing reserve of at least 192 budget units**. The original ten-row loop and clamp fit inside that reserve; if it is absent, the click is discarded without a CPU/RAM mutation. It never refills budget, disables interrupts, raises `g_in_handler`, pumps a scheduler, or resumes a suspended call. Ordinary native yield/preempt behavior remains unchanged. Unexpected partial/unwind/return/budget/scheduler behavior halts and throws: there is no pretend RAM rollback or continuation fallthrough.

Admission requires the real `g_cpu`, registered running EE thread, no handler/reentrancy/pending scheduler/HW interruption, retail GP/COP0, `r19=R`, `r17=R+0x28000`, `r15` equal to the native current ordinal, and RA `313154` or `3132e4` (the two source routes to the semantic getter). The caller stack must fit, be aligned, not alias the recipe allocation and, when registered, remain inside its thread stack. Both **complete callee machine-code spans** are fingerprint-bound in addition to native entry/getter words and full generated-unit admission. The exact live row, ID, mode, count, scroll, cache and selector fields are checked before dispatch.

Success compares the native return, current/scroll/cache/highlight state and thread identity, then restores the **entire Cpu** (including original PC/RA and upper/vector/FPU lanes), except the original charged budget and signed latched `r15`. A direct-AOT label need not have `c.pc` equal to its label; PC is restored, not manufactured. The original `3132e8` consumer then runs normally.

## 3. Scoped confirm and original ingredient/status guards

Only the **original confirm operand read at `0x11e870`** may receive a one-shot `0x2000` bit. Nothing writes global `0xadea30`. `Bridge::pressed_read` requires:

- the same live allocation and native recipe generation;
- an armed down/up on the same source cell, viewport, geometry and complete native list;
- original setter completion: current ordinal is the clicked filtered ordinal and scroll/cache remain valid;
- original recipe consumer completion: selected ID is the clicked recipe ID;
- selector `a0=G+58`, `ra=0x1422b0`, saved callers `[sp+32]=0x31ade8`, `[sp+48]=0x313424`;
- enabled native selector and native confirmable bitmap bit1.

A missing setter, stale selected ID, changed ingredient eligibility/list/geometry, wrong consumer or duplicate up/read yields the original operand unchanged. Parent must exclude competing controller navigation/confirm in that same evaluation and discard old queued input on ownership changes. The component does not own a second transport queue.

The original `0x11e830` still decides its return: bitmap1 returns disabled-confirm **3**, bitmap3 may return accepted **1**. `0x313424` only enters original stage1 through `0x13cc38(R,1)` on accepted1. The witness executes that actual accepted consumer; no host function returns 1 on its behalf.

### Ingredient closure, without a fake crafting result

Original `0x31357c` reads the selected recipe ID and uses **actual `0x18895c`** to locate the 24-byte stock recipe descriptor at `0x712fa0`. It scans up to four ingredient IDs at descriptor+2/+4/+6/+8. **Actual `0x2d7768`** classifies ingredient types from the native range table `0x896e40` / type table `0x896e60`.

The recovered status field is `s16[R+0x28000+29974]`; it is not a boolean craft-success flag:

- Owned/status bytes at `0xd26fb0 + 3*ingredient` can bypass the recursive ingredient checks.
- For the normal equipment/material branch, `0x2d7aa4` is an independent validity predicate. If admitted, native status becomes at least **2**, and **actual `0x18a94c`** reads quantity at `0xd04d98+ingredient`. Quantity **<2** raises status **3**.
- Type7 takes **actual `0x31aca0`**, scanning the native type7 range `226..565` for positive status bytes. Its original return controls status **1 versus 3**.
- Other native type/status paths remain the original code; the bridge does not emulate them.

Original **`0x313b00`** re-evaluates these guards and chooses stages from this status:

| Status | Observed original route |
|---|---|
| 0 | stage4 |
| 1 | stage3, then original subsequent branch |
| 2 | stage6, with conditional stage2 / original per-ingredient selection |
| 3 | warning/description stage10 |

The bounded witness uses actual stock recipe10 (`104,101,-1,-1`) and recipe99 (`61,226,-1,-1`). It executes original descriptor lookup, type classification, quantity and pool predicates, status arithmetic, and the status0/2/3 stage switch. The type7 status1/3 predicate is separately executed. The `0x2d7aa4` validity endpoint is an **explicit controlled boundary**, exercised both true and false; this is not a claim to have executed that complete downstream predicate. Dialog/UI rendering, description formatting, recursive stage cleanup and the final item-result consumer are also explicit boundaries. Nothing calls `0x196030` in this test.

The clicked recipe ID and result `-1` remain unchanged across the ordinary ingredient/status tests; inventory and global input bytes are compared unchanged. Missing ingredients retain the original warning route. This proves **selection and original guard preservation**, not creation of an item, successful crafting, or late-game reachability.

## 4. Native birth/lifetime and optional seam wiring

`Bridge` is unsupported unless constructed with the actual exact boot digest. Even then, an address alone cannot activate it:

| Hook | Parent passes to bridge |
|---|---|
| PRE `317488` (kind12 registration returned) | `lifetime(317488, r16)`; allocation bound, stage inactive |
| PRE `312ec8` (actual recipe initializer) | `lifetime(312ec8, a0)`; fresh recipe generation |
| PRE `313558` (recipe update return) | `lifetime(313558, r19, signed(r14))`; `-1` continues, other values retire recipe interaction |
| PRE `317490` (before native free) | `lifetime(317490, r16)`; retire allocation |
| PRE `142338` | For actual `a1=R+2416`, begin the native draw using current host frame/viewport |
| PRE `117e68` | Forward bound recipe highlight draws: `row_draw(ram,{117e68,sp,r21})` |
| PRE `142704` | `finish_draw(ram,{142704,r17,sp},out)` |
| PRE `3132e8` | Poll the existing transport; handle event and service original setter intent before mapping |
| READ `11e870` | `pressed_read(ram, live,{11e870,a0,sp,ra},original_word)` |

`set_hooks({})` is the default. `notify` is then a no-op and `scoped_read` is an identity function. Parent-owned callbacks receive the **real runtime Cpu**, not a guessed register layout. The module has no SDL/global pad/crafting runtime registration. All observation, CPU operations and bridge calls belong on the EE thread. Clear publication/queued input and call `cancel()` or `reset()` on focus loss, modal handoff, reset, load-state, unwind, removal or boot change. `begin_draw` is only for the bound recipe draw; do not feed unrelated shared type25 draws into an in-progress recipe capture.

The optional helper writes only a fresh non-overlapping output and receipt:

```text
agent-python tools/instrument_recipe_pointer_units.py \
  --input <private/generated/retail-2f0a3fe2-text-ascii> \
  --output <fresh-owned-generated-directory> \
  --elf <private/retail-files/SLPS_256.04>
```

Do not replace any runtime/builder/CMake/exporter with this output without parent integration. Direct calls and intra-unit jumps bypass dispatcher-only hooks, hence the exact-label/read transformations.

## 5. Desktop coordinator and parent staging handoff

`Coordinator::recipe_observe(Cpu&, at1_recipe_pointer::Seam, ram)` is the new EE-only entrypoint. The desktop recipe instrumenter supplies the eight exact PRE seams in the table above. **Do not install optional `set_hooks` as well** on that path. Shared READ `11e870` remains the single existing `Coordinator::selector_pressed` hook; desktop recipe instrumentation leaves `unit_0007.cpp` byte-identical to its desktop-pointer input.

The coordinator:

- Reads `transport.environment()` at the start of every `refresh` and applies a published focus/external/widescreen/viewport context before semantic input work. Default-unpublished fixtures still support manual `set_environment`.
- Gives a registered active recipe stage ownership over its suspended parent menu; an unregistered recipe dispatcher still owns nothing. Native recipe return/free and generation changes retire queued/pending interaction.
- Captures recipe geometry with the same **interval N / present-token N+1** contract as the other owners, seals immutable copies at submission and publishes only the exact successful matching ACK on EE. Later draws never substitute for an older ACK.
- Uses the existing normalized-coordinate menu queue. A command becomes source-bound down/up intent on the actually presented cell, executes the checked original setter once, and leaves mapping/selection/accepted-stage decisions to original code.
- Refuses competing native pressed **`0xadea30`** or held/navigation **`0xadea28`** input. The pulse is tied to the exact same update SP (`read.sp + 64`), owner, native selector/call chain and generation; it is consumed once and cancelled at PRE `313558` even for continuing result `-1`.
- Revokes on failure/no-draw/overrun, stale ACK/event, close/free, focus/external/wide/viewport changes, reset/unwind/cancel or native identity/mapping/eligibility drift. There is no global LMB-confirm, raw selection write or native result replacement.

Parent-owned build/staging actions (not performed by this worker):

1. Refresh staged copies of `native/at1_recipe_pointer.hpp/.cpp` **and** `native/at1_desktop_pointer.hpp/.cpp`; compile `at1_recipe_pointer.cpp` alongside the existing desktop sources. Add the two recipe files to the desktop source inventory and source/hash validation gates.
2. Preserve/stage the changed private `runtime/src/kernel.cpp` and new `runtime/include/ps2/recipe_pointer_setter.hpp` from `runtime-desktop-v2`. Include both in runtime source/header binding. No `text_guest_heap.hpp` API change is needed; the heap's exact allocator continuation remains restricted.
3. Compose a fresh recipe stage **after** the existing dialogue then desktop-pointer stages:
   `instrument_recipe_pointer_units.instrument(desktop_output, fresh_recipe_output, elf, desktop_modal=True)`
   (CLI: `--desktop-modal`). Overlapping full units are reconstructed and compared against their exact upstream transforms; never add unknown full-unit hashes or edit generated sources in place.
4. Bind the final recipe receipt's `input`/`output`, `adapter_sources`, instrumenter digest and actual ELF digest. Its adapter inventory is the existing desktop inventory plus the two recipe sources. The final generated snapshot is the recipe output, not the now-intermediate desktop-pointer output. The receipt names the runtime setter header; the builder must also bind the actual runtime kernel/header bytes rather than treating that name as a hash proof.
5. Keep the already-settled host environment publisher, frame seal before `frame_boundary`, exact checked GS ACK path, and `cancel()` before state-load/reset/replay/ELF replacement. No additional main/system/GS callback beyond the recipe AOT seams is required.

This worker did not edit `tools/build_windows.py`, CMake, main/system/GS, other instrumenters or user data. Those integration ownership boundaries remain with the parent.

## 6. Executed verification

```text
/home/xipong/agent-work-main/scripts/agent-storage run --task at-recipe-pointer -- \
  /home/xipong/agent-work-main/scripts/agent-python -m pytest -q -p no:cacheprovider \
    tests/test_native_recipe_pointer.py tests/test_desktop_pointer_coordinator.py \
    tests/test_recipe_desktop_pointer.py
```

**5/5 PASS**, Linux C++20 Clang, `-Wall -Wextra -Werror`; complete standalone and composed recipe AOT outputs are also compiled with `-fsyntax-only`.

1. Exact-private native chain: native list render and scrolled customization operands, actual type25 final-origin arithmetic/primitive construction, original setter/clamp/highlight cache, original selected-ID mapping, original accepted/disabled selector and accepted stage1 consumer; regular/scrolled modes3/4; boundary gaps/outside/stale/NaN, changed IDs/eligibility/template/origin/cache, missing setter/wrong selected ID, native lifetime transitions, default-inert hooks; actual ingredient/status guards described above.
2. Instrumentation: exact full ELF/unit bindings, unknown drift and reinstrumentation refusal, fresh-output requirement, complete receipt hash readback, unchanged original ELF, syntax checks of changed AOT outputs.

3. Production private kernel + desktop coordinator witness: complete original setter/clamp, entire-Cpu restoration and real budget charge for modes3/4, counts1/9/16/566, all admitted visible slots, first/end scrolling and both native getter callers; 21 non-mutating admission refusals and four fatal partial-execution controls. The integrated route executes the original render geometry, original setter, original ID mapping, full original selector and accepted-stage1 consumer; no successful setter/result mock stands in for those assertions.
4. Exact recipe ACK copying versus later disjoint geometry; failed/no-draw/stale presentation, gaps/outside, eligibility/ID drift, focus/viewport/external/wide, native return/free, update-end cancellation, depleted budget, held/pressed controller arbitration, wrong caller/selector/update-SP/stack chain, duplicate operand and cancelled-session refusal. Existing menu/EVD/dialogue coordination and host-context regression remain passing.
5. Composed instrumentation full-body binding, drift/reinstrumentation refusal, complete receipt output hashes, byte-identical shared read, and all five composed changed-unit syntax checks.

The harness intentionally bounds type dispatch and renderer/UI dependencies; removed fallthroughs and unselected branches trap. Runtime kernel/ABI is exercised with controlled scheduler/HW endpoints; this is not a real game-preemption test. Full GS pixels, real SDL/window coordinate mapping, Windows build, stock late-crafting availability and real item creation were **not** run. No game/Windows/GPU launch or user-data write occurred.
