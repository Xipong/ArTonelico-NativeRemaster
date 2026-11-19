# Точки подключения русификации к японскому retail

## Результат и границы

В точном японском ELF найдены точки подмены только отображаемого текста: загрузка/разбор EVD **`0x00195d74`**, регистрация после разбора **`0x00196014`**, подготовка диалога **`0x0013f444`**, выборов **`0x0018bdd0`**, заполнение glyph cache **`0x00131440`**. VM событий, результаты выбора, исходные команды и сценарий менять не требуется.

Адреса привязаны к настоящим байтам, прямым вызовам и проверенным частям функций; описательные имена не являются восстановленными символами. Американские offsets не использованы. Это исследованный шов, а не уже подключённый overlay. Основной FontList не содержит ни одной из 66 русских букв, хотя все они кодируются CP932: одной перекодировки недостаточно. Нужен отдельный поставщик глифов с сохранением родных управляющих команд, измерения и кеша. Общий Unicode renderer остаётся другой, более широкой задачей.

Ниже сохранена подробная техническая доказательная база и ограничения для интеграции.

## 1. Exact build binding

| Input | Identity |
|---|---|
| ELF | `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/retail-files/SLPS_256.04` |
| ELF SHA-256, rechecked | `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15` |
| RPK SHA-256, rechecked on import or offline | `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784` |
| Canonical index SHA-256, catalog binding | `d48a70e04ab8020748684f547d0bfe8f1b8307d4f6c4ca9690221479e41a353c` |
| Recompiler/runtime source | `/home/xipong/agent-work-main/toolchains/ps2-native-recomp`, commit `5d1ebbcf133cb3c31df75a294dbe38e30734c1ce` |

The actual ELF32 little-endian `PT_LOAD` has file offset `0x1000`, VMA `0x100000`, file size `0x97a6b8`, memory size `0xc27c6a`. Consequently **within this file-backed segment only**, file offset = VMA − `0xff000`. BSS addresses below are runtime guest addresses, not file offsets. ELF `.reginfo` supplies `$gp = 0x00a7ea70`.

At import reject other retail images, including prototypes with the same serial. At launch require the exact ELF, the compiled overlay’s ELF/RPK/index binding, and byte-exact original EVDs for translated events before any substitution. See [localization research](localization-research.md) and [localization workflow](../localization/README.md).

## 2. Private evidence and interpretation limits

All byte dumps, generated excerpts and decompiler output are outside project source:

```text
/home/xipong/agent-work-main/builds/ArTonelicoNative/private/localization/native-text-hooks/
  source_bytes.py                 # reproducible bounded source-byte witness exporter
  bytes/source-evidence.json      # SHA-bound spans, direct JAL sites, control table, font facts
  bytes/*.asm                     # actual original bytes/file offsets and bounded MIPS decode
  bytes/*.generated.cpp.txt       # corresponding existing EE->C++ instruction translations
  AtHooks.java, AtHooksMore.java  # owned, no-autoanalysis Ghidra exporters
  ghidra/index.txt, ghidra/*.asm, ghidra/*.c
  ghidra-more/index.txt, ghidra-more/*.asm, ghidra-more/*.c
  ghidra2.log, ghidra3.log
  initial-plan.json, rea/handshake.json
```

The generated source examined was `private/generated/retail-2f0a3fe2-mapped/unit_*.cpp`; the exact contributing unit hashes are retained in `source-evidence.json`. Those unit files can contain many functions and interior labels: a unit/entry ID is **not** a recovered game function.

REA's owned MCP import refused the MIPS architecture before opening the target. Stock Ghidra 12.1.4 could import it directly with the existing JDK, using `MIPS:LE:64:default`, but that generic language does **not** faithfully implement the EE instruction set. Many decompilations stop at EE MULT/MMI or misinterpret instructions. Their truncated body spans are not authoritative function extents. The clean byte-pair lookup at `0x13153c`, classifier at `0x132fec`, and resource scan at `0x102610` are useful corroboration; other claims use original instruction words plus the existing EE-aware translations. `source_bytes.py` deliberately leaves unhandled words explicit rather than pretending to be a complete disassembler.

An initial headless attempt failed because the storage wrapper's project path contained a dot-prefixed component. Subsequent owned, dot-free project paths worked; temporary Ghidra projects were deleted. No shared active binary session was changed. No game was executed, no new tool was installed, and no runtime/source integration was applied.

## 3. Resource loading and EVD identity

| VMA / file offset | Observed role and evidence |
|---|---|
| `0x00102610` / `0x00003610` | Filename lookup over **2,805** 12-byte entries starting at VMA `0x003e6d88` (file `0x002e7d88`); compares names, advances by 12, returns matching entry or null. `bytes/resource-index.*`, `ghidra/00102610.c`. |
| `0x00102684` / `0x00003684` | Separate scan of **671** FP descriptors at `0x00409da8`; each descriptor supplies an inner table pointer and count. Returns matching inner entry and writes outer FP ordinal through the second argument. Do not confuse this with the root RPK table. `bytes/resource-index.*`. |
| `0x00102298` / `0x00003298` | General resource loader: `a0` filename, `a1` output-size pointer; return `v0` resource buffer. It tests transformed names/FP membership and falls through to original-name loading; relevant callers then copy/free the returned allocation. `bytes/resource-load.*`. |
| `0x00195d28` / `0x00096d28` | Formats the literal path template at VMA `0x00a0a750` from an event number: `a0` destination, `a1` number. `bytes/evd-name.*`. |
| `0x00195d4c` / `0x00096d4c` | Event-size wrapper: formats the event path then calls `0x00102fe0`. `bytes/evd-name.*`. |
| `0x00195d74` / `0x00096d74` | EVD load/copy/parse: `a0` event number, `a1` destination descriptor, `a2` caller-owned raw EVD storage. Calls name formatter and `0x102298`, copies the resource to caller storage, frees the temporary resource, then builds runtime pointers. Examined return completes at `0x0019602c`; next entry begins `0x00196030`. `bytes/evd-load-parse.*`. |

Direct original JAL references to the parser occur at `0x00195c60` and `0x001960ac`; these are caller **sites**, not asserted containing-function entries. The existing mapped translation does not cover every nearby caller instruction. A future AOT probe build must check entry coverage, not assume static discovery implies runtime reachability.

### Parsed runtime descriptor

At parser entry retain `(event number, descriptor pointer, raw-storage pointer)` in an external registry. Bind the event number through the actual path formatter, not resource-table ordinal.

Observed descriptor layout:

- `+0x00`: dialogue count.
- `+0x04`: **pre-existing caller-provided** dialogue-record array pointer. The parser fills records of **24 bytes**; it does not allocate this array here.
- Each record has header-derived fields at `+0x00`, `+0x04`, `+0x08`, `+0x0c`, `+0x10`, `+0x12`, and a guest string pointer at **`+0x14`**. Some source fields are narrowed/split by the loader; retain the catalog's full five source words for identity.
- Descriptor `+0x08`, `+0x0c`: pointers to the two original VM streams.
- Descriptor `+0x10 + group*40 + option*4`: choice-string pointers; a null terminates each populated group. This is ten pointer slots per group, **not a proven ten-choice safety guarantee**: the last null consumes a slot and the consumer separately scans with a different limit.
- Descriptor `+0x330`: stored choice-group count, narrowed to 16 bits.

Useful post-parse probe: **`0x00196014`**, before the success/epilogue sequence. At that interior point `$s2` still holds the descriptor and `$s0` the caller raw storage. Event identity must have been recorded at entry; `$a0` is no longer the event number. This is a registration/readback seam, not permission to mutate VM data.

Registry keys should be `(descriptor lifetime, event path, dialogue ordinal)` and `(descriptor lifetime, event path, choice group, option)`, plus the original string pointer/source hash. Invalidate on reload/free/reuse. Do not use fourth-header-word values as unique IDs.

## 4. Dialogue and choice consumers

### Dialogue: exact ordinal → runtime record → string

- **Interior `0x001927d8`** in the dispatcher at `0x00191538` corresponds to the examined dialogue opcode `0x7ffff062`. It obtains an operand from the current VM word stream, multiplies that operand by **24**, adds descriptor `+4`, and passes the resulting record to `0x0013f4e0` or `0x0013f504`. Calls occur at `0x00192818` / `0x0019284c`. This directly supports dialogue **ordinal**, rather than header-word identity. Evidence: `bytes/dialogue-vm-lookup.*`, `ghidra/00191538.c` (partial).
- Both wrappers call **`0x0013f444`**, with the record pointer in `a0`. This common consumer loads the text pointer from record **`+0x14`** and forwards it, with header-derived presentation arguments, to **`0x0013ed88`**. That routine receives the string in **`a0`**. Evidence: `bytes/dialogue-record-consumer.*`, `ghidra-more/0013f444.c`.
- `0x0013ed88` copies the string into a message slot and sets up measurement/layout. At `0x0013f2e0` it calls the string-copy routine with destination **slot + `0xf4`**, then stores that destination as the text-render object's pointer at **slot + `0x40`**. It calls measurement `0x00132af0` at `0x0013f2ec`. Slot stepping elsewhere is 480 bytes. **No safe expanded-translation capacity has been established**; do not feed arbitrarily longer strings into this copy. Evidence: `bytes/dialogue-setup.*`.
- A message-frame draw site **`0x0013e8b8`** calls **`0x0013233c`**, `a0` drawing context and `a1` text object at slot + `0x40`. The text object's first word is the guest string pointer. Evidence: `bytes/dialogue-draw.*`.

### Choices: exact group → original strings → menu items

**`0x0018bdd0`** is a concrete choice-list consumer, `a0` descriptor/event state, `a1` group selector, `a2` additional behavior flag. For nonnegative groups it selects **descriptor + `0x10` + group*40**, walks its string pointers until null (with a separate scan limit of 20), obtains byte lengths, and places the original string pointers into menu-item data. The selection function also supports **`-1` and `-2` non-EVD sources**; do not label those as EVD groups.

The item string assignment is at **`0x0018bf90`**: the selected pointer is written to item +4. The menu container is initialized through `0x002bebb8`, with item storage at descriptor + `0x5828`; event drawing invokes `0x002bec78` for that menu. A shared main-font draw for every menu item has **not** been followed through its indirect widget callback.

The VM's common callsite is **`0x00194648`**, with two setup branches at `0x0019461c` / `0x00194634`. After the consumer returns, the VM uses the returned selection to choose its original control-flow destination; preserve that return value and branch logic. Evidence: `bytes/choice-vm.*`, `bytes/choice-setup.*`, `ghidra/0018bdd0.c` (partial). This identifies a string seam without replacing choice gameplay.

## 5. Actual control-code dispatch

**`0x00132fec`** classifies the bytes at `a1`, writes consumed-byte count through `a0`, and returns token ordinal or `-1` for ordinary two-byte text. It rejects signed-negative leading bytes from ASCII command matching. It scans **25** `{consumed length, prefix pointer}` entries at VMA **`0x0058df00`**, file **`0x0048ef00`**.

**`0x00133128`** calls that classifier and branches through the 25-word jump table at VMA **`0x00985978`**, file **`0x00886978`**. It is called by both drawing (`0x13233c`) and measurement (`0x132af0`), with a measurement/draw mode argument. Preserve both consumers, not only the visible draw branch. Exact rows and all branch destinations are in `bytes/source-evidence.json`.

| Ordinal | Prefix | Consumed bytes / handler VMA |
|---|---|---|
| 0 | `CR` | 2 / `0x001331d0`, calls line-advance `0x00132218` |
| 1–8 | `CLBK`, `CLRE`, `CLGR`, `CLBL`, `CLNR`, `CLR1`, `CLG1`, `CLP1` | 4; color-state branches |
| 9–12 | `RG`, `AL`, `SP`, `IM` | 8, 4, 4, 4; `IM` branch `0x00133304` |
| 13 | `F` | 2 / `0x00133a9c`; the separate cache-preload scan interprets its next byte as bank selector |
| 14 | `SC` | 4 / `0x001334e8` |
| 15–18 | `4X`, `2X`, `1X`, `HX` | 2; separate scale-state branches |
| 19–23 | `VB`, `WF`, `TS`, `TGXY`, `TG` | 4, 4, 2, 10, 2 |
| 24 | `#` | Special variable-span path at `0x001337dc`; base consumed length 2 |

The `#` classifier extends a run following a decimal selector until the next `#`, a high-bit byte, or NUL. The dispatcher then has distinct selector-`0`, selector-`1`, and fallback branches, configuring TIM-font data and invoking separate font measurement/draw routines. It is **not** an XML-like span parser and is not simply the main bitmap-bank switch. Full legal argument domains, every animation effect and `#` state interaction remain unproved; preserve original handlers and opaque bytes. Control argument helper **`0x00130b94`** accumulates base-16 digits, so the observed `SC15` string is not evidence that all numeric arguments are decimal.

Evidence: `bytes/control-classifier.*`, `bytes/control-dispatch.*`, clean classifier `ghidra/00132fec.c`; the dispatch decompilation is incomplete at indirect/EE instructions.

## 6. Main bitmap lookup, cache fill and draw

| VMA / file offset | Observed role |
|---|---|
| `0x00131318` / `0x00032318` | Pre-scans a string (`a0`), uses the control classifier, checks/reuses cached glyphs, allocates a slot on a miss, calls the fill function, and records code/bank cache keys. |
| `0x00131598` / `0x00032598` | Searches **210** four-byte cache entries at BSS **`0x00c2ead0`**. Key is the two source bytes combined high-byte-first plus bank; `a0` points to those bytes and `a1` is bank. Returns cache slot or −1. |
| `0x0013153c` / `0x0003253c` | Font-list lookup: **`a0` is a pointer to two encoded bytes**, `a1` bank; loads list pointer from `0x0058de80 + bank*4`, compares two bytes, advances by two until NUL, returns glyph ordinal or −1. This is not a Unicode-scalar ABI. |
| `0x00131440` / `0x00032440` | Glyph fill: `a0` two-byte character pointer, `a1` destination cache slot, `a2` bank. Calls `0x13153c`, uses bank pointer table **`0x0058dea8`**, multiplies glyph ordinal by **288**, and copies **24 rows × 12 bytes** to the cache. Actual return at `0x00131534` plus delay slot. |
| `0x00131f64` / `0x00032f64` | Ordinary-character presentation path: checks cache key, uses cached-slot route on a hit and queued glyph route on a miss. Called by the ordinary-text step `0x001320dc`. |
| `0x00131c2c` / `0x00032c2c` | Emits queued glyph draw packets, including texture/state and sprite coordinates; also used to flush before control effects. Static packet construction, not host graphics acceptance. |
| `0x0013233c` / `0x0003333c` | Main string draw: text pointer at `[a1]`, control dispatch before ordinary-character handling, final glyph-packet flush. Called from several UI/dialogue paths. |

The fill's source list and bank are now bound to this ELF:

- Bank-0 FontList pointer at **`0x0058de80`** (file `0x0048ee80`) → **`0x00644ef0`** (file **`0x00545ef0`**).
- FontList has **4,558 bytes / 2,279 two-byte entries** before NUL; SHA-256 `5ea5c0a054f82f5e61a58d6473093db3bb2045b84e028071a3246dc963e93dca` (excluding NUL).
- Bank-0 glyph pointer at **`0x0058dea8`** (file `0x0048eea8`) → **`0x006460c0`** (file **`0x005470c0`**).
- Initial table entries for banks 1–9 are zero in these source bytes. Do not assume arbitrary bank selectors are initialized/valid at runtime.
- Cache canvas base is BSS **`0x00c2ee20`**. Fill destinations have a `0x100`-byte prefix, **256-byte row stride**, **21 slots per row**, 12 bytes per glyph row, 24 rows. Slot position is derived from quotient/remainder by 21. This is the 24×24/4-bpp bitmap path, not the nine font.fp TIM2 assets.
- Fill sets dirty byte **`$gp - 0x7abe` = `0x00a76fb2`** at `0x00131524`. A replacement fill must retain that update and cache-key/lifetime behavior; copying a host glyph into arbitrary guest RAM is insufficient.

All **66 Russian letters including Ё/ё** encode as two bytes in Python's strict `cp932`, but **0/66 occur in this FontList**. Thus successful encoding does not establish rendering. Missing-index fallback is not safe to assume: this fill uses the returned index in source-address arithmetic without a newly established missing-glyph guard.

Evidence: `bytes/font-index.*`, `bytes/glyph-fill.*`, `bytes/cache-index.*`, `bytes/main-cache-preload.*`, `bytes/glyph-draw.*`, `bytes/string-draw.*`; clean `ghidra/0013153c.c` and `00131598.c`. All battle fonts and the indirect choice-item drawing callback are outside this proof.

## 7. Recompiler interception, without a gameplay replacement

At the pinned upstream revision:

- `recomp/main.cpp:125,203–210,335–341` accepts **`--probes FILE`** and passes the parsed addresses to `CodegenOptions.probes`.
- `recomp/codegen.cpp:233–259` emits **`probe(c, guest_pc)` before the selected translated instruction**. It emits instructions only where `p_.is_code(address)` is true: a probe file alone does not discover code. Add genuinely needed function entries through `--entries`, preserving the parent's existing entries.
- `runtime/src/dispatch.cpp:301–304` implements the current probe as a register log (`a0`–`a3`, `ra`, `v0`). It has no overlay loading, callback registration, skip return, or string-memory dump. A custom bounded observer belongs in the parent's project-owned runtime/build patch, not the shared checkout.
- Generated direct calls can invoke `unit_XXXX(c, entry_id, depth+1)` directly, and local branches use `goto` / entry switches. **A global `ps2::dispatch` hook alone misses such calls.** The probe/instruction-emission seam or an explicit guard at the emitted function label catches them.
- Treat the probe's explicit `guest_pc` as its address; `c.pc` need not track every sequential guest instruction. Keep guest pointers as addresses accessed through runtime memory helpers, never cast them into native host pointers.

Suggested initial probe set (data collection, not substitution): `0x195d74`, `0x196014`, `0x13f444`, `0x18bdd0`, `0x132fec`, `0x131440`, `0x13233c`. Use bounded, deduplicated logging; the last three can be very hot. These are non-delay-slot points in the examined paths. Regenerate into a fresh private output and inspect actual emitted probes; no such producer/runtime build was executed by this investigation.

The existing `probe` returns `void` and generated code continues afterward. Merely changing `c.pc` inside it does **not** skip the original glyph fill. A real fill override needs an explicit handled/fall-through guard at `L_00131440` (before the prologue), or equivalent emitted logic. For a handled presentation leaf, preserve guest call/return state and budget semantics; the normal path must remain byte-equivalent on a miss/disabled overlay. Do not stub the event player, selection function, resource loader or renderer to unconditional success.

## 8. Smallest concrete implementation to hand to the parent

1. **Identity registration, no game-state rewrite:** observe parser entry/post-parse, enumerate runtime pointers, and bind them to existing catalog IDs and hashes. Preserve raw EVD, both streams and all headers.
2. **Text-only lookup:** at dialogue record setup (`0x13f444`) or the source-pointer assignment for an EVD choice (`0x18bf90`), resolve the registry key and compiled typed segments. Let unmodified records and non-EVD `-1/-2` menus follow their original path.
3. **Bounded Russian option:** the overlay remains Unicode at its boundary, but a host adapter can strictly lower only proven two-byte CP932-encodable Russian text, rejoin opaque segments unchanged, and supply host-rasterized 24×24 tiles through the **`0x131440` cache-fill seam**. This is a proposed restricted renderer adapter, not arbitrary Unicode support or an implemented consumer. It avoids replacing control dispatch, sprites, typewriter progression and choice outcomes. Reject unsupported code points rather than using replacement characters. Retain the old glyph/bank path for Japanese, Hymmnos and icons.
4. **Ownership/capacity before mutation:** use explicitly owned guest storage with a proved lifetime; do not invent a spare RAM range or keep a temporary host pointer. Account for dialogue's internal string copy. For the first smoke, use a source-bound string no longer than the original encoded payload; expanded translations require a separately proved capacity/copy change. Keep renderer-object and source-pointer association when dialogue copies text.
5. **No-op first, then one visible Russian line:** verify original text, controls, event flow and selection result unchanged with the adapter enabled but no targets. Only then enable one bound smoke and prove glyph appearance, dirty upload, baseline, scale and line wrap in the parent-owned runtime. Verify a real EVD choice separately before claiming shared glyph coverage. Keep `font_verified=false` until that evidence exists.

If the project requires **general Unicode rather than the restricted Russian adapter**, registry + setup/draw addresses remain usable, but code-point iteration, width measurement, pagination/typewriter counters, cache keys and native drawing need a coherent new consumer. Replacing only the visible string draw at `0x13233c` is insufficient because `0x132af0` separately measures/control-scans legacy bytes.

## 9. Newly exposed rebuild boundary and remaining proof

**Choice padding: исправлено в parser/rebuilder.** Инструкции **`0x00195fc0–0x00195fd8`** переводят положительную NUL-inclusive длину на `floor(length/4)*4 + 4`, как и у диалога. В исходных **5042 choices нет ни одной длины, кратной четырём**: ordinary `ceil4` давал тот же no-op результат, но неверно работал для новых длин перевода. В исходных диалогах таких длин 17, поэтому их правило уже проверялось данными.

Добавлены регрессии: длина 4 перед следующей опцией, длина 4 после замены текста и все остатки длины 1–8. Старый код провалил три случая; исправленные parser/rebuilder прошли **33 теста и 23 subtests**, включая весь retail corpus. Отдельно повторён весь prototype corpus — побайтное no-op равенство сохранено. Формулы, fixtures и документация приведены к реальному loader. Это форматная проверка: безопасность runtime-подмены по указателю всё ещё требует соблюдения владения и ёмкости буфера, описанных выше.

Still unproved:

- Dynamic reachability/ABI observations on this exact native Windows build, and AOT coverage of every chosen probe.
- Correct descriptor lifetime tracking across nested events, reloads, frees and address reuse.
- Complete control-effect semantics and whether alternate dialogue/choice/UI routes bypass the identified setup calls.
- Choice-item indirect draw callback through the menu framework; therefore the main bitmap path is not yet a proven universal choice font path.
- Expanded string-copy capacity, translated pagination/typewriter pacing, proportional typography and any general Unicode policy.
- Native font rasterizer, cache upload/readback, Russian screenshot acceptance, Hymmnos/buttons, battle/menu font coverage and save/load interaction.

**Delivered:** addresses and source-bound private witnesses, not a runtime patch, ready translation, verified Russian font or gameplay replacement.

## 10. Parent-observed boot stall: confirmed native context

The parent's `private/evidence/retail-win-boot/native.log` records 600 frames, three GS primitives, and thread PC `0x001341d1`; the 3,600-frame diagnostic was subsequently reported unchanged. The runtime defines `kUnwind = 1`, so the low bit is an unwind marker, not a misaligned MIPS instruction. The guest waiting instruction is **`0x001341d0`**, inside the image-loading function **`0x00134040`**, not an input wait.

Original bytes and the EE translation establish:

- `$s1 = 0x1000b000`; the loop tests **DMA channel 3 FROM_IPU CHCR.STR, bit 8**. It continues until that bit clears. `$s0` is the current macroblock chunk, `$s2` the output pointer, `$s6` remaining macroblocks; successful completion subtracts the chunk and advances output by chunk × `0x400` bytes.
- **`0x00134ab8`** writes output MADR `0x1000b010`, QWC `0x1000b020` as macroblock count ×64, and CHCR `0x1000b000 = 0x100`.
- **`0x00134b6c`** writes requested/current background IDs at BSS **`0x00c3ee20` / `0x00c3ee24`**, performs preparatory work, and calls `0x134040` at `0x134b90`; `0x134b98` is the return address.
- **`0x00134c34`** compares those IDs and reloads through `0x134b6c` at `0x134c8c`; `0x134c94` is the return address. Thus both stack entries fit the actual original calls.
- `0x134040` loads a resource selected from VMA **`0x0058e060`**, reads its width/height at resource offsets +8/+10 and builds an IPU decode/output path. The table contains `.ipu` backgrounds, including `res/IPU/MENU_BG.ipu`; the log does not provide the selected ID, so this investigation does not assert which filename was active.

Private witnesses: `native-text-hooks/boot-stall/ipu-background-loader.*`, `ipu-output-start.*`, `ipu-load-callers.*`; supporting saved decompilations `ghidra/00134040.c`, `00134ab8.c`, `00134b6c.c`, `00134c34.c` (subject to the generic-MIPS limits above).

Историческая гипотеза о порядке DMA впоследствии подтверждена и исправлена в проектном runtime — см. [native-boot.md](native-boot.md). Исходный код запускает output DMA в **`0x13415c` до IDEC**, затем повторно задаёт его в **`0x1341c8`** цикла ≤1023 macroblocks. Runtime маскировал QWC до 16 бит и синхронно выдавал весь результат из IDEC: предварительные **6144** qwords забирались раньше перенастройки на **65472 + 6208**. Наблюдалась нехватка ровно **6144** qwords. Приватный bitstream-тест дал RED→GREEN после переноса IDEC в очередь аппаратных событий; отдельно прошёл save/load ожидающей команды. Исправленный Windows EXE дошёл до первой сцены и диалогов. Ни STR, ни проверка ввода не были подменены фиктивным успехом. Byte witnesses этого раздела сохраняют исходную картину loader; реализация исправления и реальные прогоны описаны отдельно.
