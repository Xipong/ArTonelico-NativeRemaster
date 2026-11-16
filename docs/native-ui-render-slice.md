# Native PC UI draw slice — integration handoff

## Реализованный consumer

Только собственная дочерняя **System → PC settings** (9 type-15 widgets).
Оригинальные шесть настроек, selector, enter/update/cancel, декоративные
анимации и корневой седьмой пункт остаются на прежнем пути. Это не host overlay.

Путь принятой страницы:

`actual widget runtime → 119060 pixel wrapper → 1163b0/1163e4 list →
 original 10694c DMA flush → native glyph assets / quads → RGBA canvas →
 ordered native-ui render request → native_ui compute → compatibility framebuffer`.

- Вставка находится в **реальном цикле списка**, после обновления animation/
  owner transform. Принятая ветвь идёт в существующий `116404` epilogue:
  guest text constructor/classifier/lookup/bitmap-copy/GS glyph packets для
  дочернего списка **не исполняются**.
- Перед native command исполняется настоящий `10694c` buffer flush. Его return
  — существующая resumable метка `1163e4`; RA исходного списка уже сохранён
  оригинальным prologue. Yield не оставляет host pending batch/guest pointer.
- Renderer admission синхронный, через обычный EE→VU→render outbox. Request
  владеет shared completion до notify, render копирует canvas в submit arena
  **до** ответа EE. Никаких новых frame/present ACK и новых simulation ticks.
  VU owner отдельно отказывается при masked/held PATH3; render owner — при
  незавершённом GIF tag. Завершение EE DMA само по себе не доказывает, что
  отложенный GIF уже дошёл до framebuffer. Эти read-only probes ничего не
  проталкивают через маску и не сбрасывают старые packets.
- При отказе renderer исходный list продолжает работу и строит настоящие
  original fullwidth glyphs. Дополнительный штатный DMA flush может уже быть
  выполнен; это не обещание побайтно одинаковых CPU budget/буферных индексов.
  Guest framebuffer draw order сохраняется, а не заменяется поздним overlay.
- False до DMA допуска: чужой owner/caller/epoch/template/source, watch,
  отрицательный budget, неполный normal-RAM draw context, suppressed draw,
  изменённые geometry/style, неподдержанный scalar/metric/line bounds.

## Native assets / русский текст

`at1_native_ui.hpp` содержит `Glyph`, `Quad`, `Canvas`, bounded layout/paint
и CPU blend oracle. В native command нет GS registers или texture addresses.
Canvas — самостоятельный RGBA target с явной геометрией/пикселями; только
hardware bridge выбирает совместимый framebuffer.

Windows provider один раз строит собственный immutable atlas из bundled
`assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf`, exact face
`Rounded Mplus 1c Medium`, weight500/em20/baseline19, private GDI registration.
Используется существующий `at1_font_raster` provider, не guest FontList.
161 scalar (printable ASCII, А..я, Ё/ё), метрики и 24×24 alpha4 tiles.
Только полностью построенный atlas допускает native page. Нет зависимости
от optional RU text package или bootstrap. Нет host/system-font substitution.

Новые native подписи: «Настройки ПК», «Разрешение», «Полный экран»,
«Частота показа» (presentation, не EE), «Курсор», «Масштаб (перезапуск)»,
«Применить / проверить», «Сохранить изменения», «Назад / отмена».
Числа, выделение, Keep/Apply и status берутся из **уже опубликованных и
проверенных stack-owned original widget strings**, не из более позднего
HostView. Произвольные ASCII host diagnostics не переводятся по догадке.
Fallback сохраняет прежние латинские fullwidth labels и не требует native font.
Русский здесь относится только к новой PC page, не к полной локализации игры.

## GPU boundary / limits

`at1_native_ui_bridge.hpp` допускает только primary WGPU + CT32/CT24,
не alias/wrap, корректный pitch, исходный fixed-coordinate offset,
нулевые framebuffer write mask/scan mask и валидный scissor. Frame target —
**context0** из настоящего glyph packet `131c2c` (`PRIM=0x156`), не из
предыдущей декоративной draw. `PRMODECONT=0` отказывается. CPU/mirror,
external GS, experimental HW lane и всё неподдержанное сохраняют original draw.

Самостоятельный новый UI consumer задаёт white source-over, opacity0..128,
не пишет depth. Не наследует случайные texture/blend/depth-test параметры
предыдущей декоративной примитивы. Native compute использует только canvas,
clip и target binding; это не вызов старого GS raster interpreter.
Transparent pixels сохраняют все destination bytes. Остальные используют
signed floor `/128`. CT32 пишет alpha нового UI; CT24 через существующий
format-aware `locate/store` меняет только RGB, сохраняя физический high byte.
Перед командой — `flush_all()`. Native framebuffer writes отмечены для HD
shadow, rendered pages, decode cache и hwcache. Retained source fields,
presenter/deinterlace history, timer flush-before-submit и ACK code не изменялись.

Это bounded CPU-rasterized native 2D UI + compute framebuffer bridge,
**не** новый общий 2D/3D renderer и не independent render-pass scene graph.
Есть синхронный render-owner round trip и canvas upload на каждый draw.
Снижение времени кадра не измерялось и не заявляется.

## Файлы / интеграция родителем

Новые canonical → runtime mappings (добавить в build/package source inventories):

- `native/at1_native_ui.hpp` → `runtime/include/at1_native_ui.hpp`.
- `native/at1_native_ui_bridge.hpp` → `runtime/src/gs/gpu/at1_native_ui_bridge.hpp`.
  Второй header — GPU overlay; его relative `../gs.hpp` рассчитан на runtime location.

Изменены canonical `native/at1_system_menu.{hpp,cpp}` и существующие mirrors;
`tools/instrument_ui_text_units.py`, `config/game-bindings/slps-25604-ui.json`;
в runtime: `src/gs/gs.cpp`, `src/gs/queue.hpp`, `src/gs/gif.{hpp,cpp}`,
`src/system.cpp` (только `kNativeUi` VU forwarding case),
`src/gs/gpu/gpu.{hpp,cpp}`, `src/gs/gpu/gs.wgsl`. Все runtime пути здесь относительно `upstream/runtime/runtime/`.
Новые test sources: `tests/native_ui_cpu.cpp`, `tests/native_ui_gif_cpu.cpp`,
`tests/test_native_ui.py`, `tests/run_native_ui_compile.py`; расширены
`tests/native_system_page_test.cpp`, `tests/test_native_system_page.py`,
`tests/test_game_source_bindings.py`.
Новых production `.cpp` и CMake compilation units нет. Существующие `at1_system_menu.cpp`,
`at1_font_raster.cpp` и GDI link уже зарегистрированы в canonical CMake.
Родителю нужно сохранить их и включить новые headers в binding/export inventory;
`build_windows.py`/`package_port.py` этим worker не редактировались.

UI producer changes:

- `module_sources` receipt теперь дополнительно содержит **`native/at1_native_ui.hpp`**.
  Родителю обновить exact UI owner/source-key validation и соответствующие fixtures.
  Bridge header/shader принадлежат runtime source binding, не UI AOT module receipt.
- Changed AOT units: **0005, 000C, 0073**. Новый 0005 prefix содержит
  `at1_system_menu.hpp` и `PageBinding`, а `1163e4` получает explicit branch.
- `PageBinding` добавляет `native_list_resume`, `native_list_caller`, `fade`.
- `pc_page.bodies` дополнен `packet_flush`, `widget_pixel_wrapper`, `glyph_packet` с полными
  ELF/AOT pins. Проверяются также entry table + dispatch cases для real flush259
  и resume137. Новая profile SHA; старые UI receipts не переименовывать в свежие.
- В shader добавлен compute entry **`native_ui`**, `kPipelines` увеличен на один.
  Старые pipeline indices не перенумерованы. Shader embedding штатный gs.wgsl.
  Старый `PS2_GS_SHADER` без `native_ui` остаётся compatibility renderer: новый
  pipeline отсутствует, list falls through, а не ломает startup.

## Выполненные focused checks / отложенный QA

- Actual source-bound AOT lifecycle: **2 passed**, native sink принят 3 раза;
  6 original DMA flushes, 1 контролируемый SDK yield с реальным source resume.
  При accepted native child glyph leaf — trap; при renderer refusal выполнен
  настоящий original glyph/cache consumer. Всего 10 945 original bitmap copies
  в baseline/fallback cases, 95 поддержанных pairs, original font/template/stack intact.
  Font/render boundary в native positive — контролируемая fixture, не GDI/GPU.
- Финальный focused source/UI/AOT проход — **21 passed / 21 subtests**.
  В него включён geometry/alpha/target contract с strict GCC ASan/UBSan.
- Дополнительный actual `gif.cpp` state/probe contract — **13 checks / 1 passed**,
  strict GCC ASan/UBSan: held, masked, partial stream и неизменность refusal.
- Windows C++20 syntax: canonical System module и complete `gs.cpp`, `gpu.cpp`,
  `gif.cpp`, `system.cpp` — **passed**. У `system.cpp` остался existing warning
  о `_close` dllimport, вне нового VU case. `tests/run_native_ui_compile.py`
  не запускает runtime.
- По прямому указанию implementation-first не запускались full suites,
  полный runtime build, shader/device execution, native font specimen,
  игра/видимый input, FPS matrix, package/export/relocation QA.

Receipts (от `/home/xipong/agent-work-main/`):
- `logs/agent-runs/at-ui-source-contract-a3fca46281f845fba2e4d173452f02c6/kept/out/`
  — native-system-page-checks.json и native-ui-cpu.json.
- `logs/agent-runs/at-ui-gif-contract-dab5836281e54e539839535afb6845d1/kept/out/native-ui-gif.json`.
- `logs/agent-runs/at-ui-bridge-compile-eab8bdf13843444cb21805a83ed87d66/kept/out/native-ui-compile.json`.

Родителю после общего implementation pass: сверить producer/inventory mappings,
regenerate UI AOT, linked native-only build, затем targeted original System PC
enter/edit/return/refusal/reset и native shader/font/readback acceptance. Встроенные
logs различают `[at1-native-ui] original PC list replaced` и target refused;
GPU stats имеют отдельный `native_ui` dispatch count. Ни один из этих counters
сам по себе не доказывает читаемые русские пиксели или gameplay acceptance.

## Linked-game admission repair / actual pixels

Последующее наблюдение **на настоящем Windows runtime**, не fixture:

1. Bounded `PS2_AT1_SOURCE_TRACE` на authenticated child показал
   `refusal=1 available=1 watch=0 budget=187`, context `00ade9c0`,
   buffers **`70000770,70000000`**, count122, suppress0. Контекст действительно
   в normal RAM, но packet buffers — EE scratchpad. Исходный ELF table
   `gp-32408 = 00a76bd8` содержит `70000000,70002000`; original
   `1068c0/1069d0` выбирает эти банки, а DMA table сохраняет SPR source flag
   `80000000/80002000`. RAM-only fixture подменял эту таблицу и скрывал дефект.
2. После этого исправления следующий реальный отказ был hardware admission:
   **`FRAME_1=010a0000`**, то есть **CT24**, а не CT32. CT24 теперь явно
   передаётся отдельным native parameter до format-aware shader storage;
   pitch/wrap/scissor/mask/offset/context guards не отключены. CT16, MMIO,
   aliases, masked/held/partial GIF и unsupported renderer lanes остаются
   original fallback, без предположения, что EE DMA уже равен render completion.
3. Реальный дополнительный `10694c` flush clobbers caller-saved `a0` через
   SDK DMA call. На post-flush refusal восстановлен original list context
   `a0=s3`, только при authenticated header + exact durable resume RA + saved
   original caller. Иначе fallback попадал в glyph consumer с DMA argument:
   промежуточный capture действительно содержал пропущенные латинские glyphs.
   Regression теперь clobbers `a0` на SDK boundary и проверяет fallback context.

### Выполненные проверки

- Actual AOT System lifecycle с неизменённой retail scratchpad table и
  ASan/UBSan: **1 passed**. 3 accepted native canvases, 3 rejected renderer
  submissions с original glyph fallback, 6 real flushes, 1 real flush-yield,
  10 945 original bitmap copies; FontList, templates и stack сохранены.
- Geometry + CT32/CT24/CT16/mask/wrap/context guards + held/partial GIF:
  **2 passed**, ASan/UBSan.
- Реальная PC-page на private **non-input Win32 desktop**, original controller
  timeline, isolated state/card/settings, cap240: **601 EE frames**, **2431
  presents**, **0 failed presents**, **200 `native_ui` GPU dispatches**.
  Vulkan `native_ui` shader compiled successfully. Это cap, не обещание
  simulation240 или performance benchmark.
- Прочитан настоящий framebuffer capture: «Настройки ПК»,
  «Разрешение: 1920 x 1080», «Полный экран: выкл.», «Частота показа: 240»,
  «Курсор: авто», «Масштаб (перезапуск): 4», «Применить / проверить»,
  «Назад / отмена». Строки целые, readable Cyrillic; исходные японские
  декоративные заголовки/нижние подсказки намеренно не локализованы этим slice.

### Точные outputs

Все пути ниже абсолютны; release `PLAYER` не перезаписывался.

- Исходный полный canonical Windows build с bounded diagnostics:
  `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/native-windows/native-ui-live-diag3/build-receipt.json`.
  Он ещё содержит прежние admission predicates и служит source-bound archive
  baseline, **не** финальным repaired runtime.
- Repaired diagnostic runtime:
  `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/native-windows/native-ui-admission-fix-diag2/ArTonelico.exe`.
  SHA256 `c6ffab340ad028e8007d6f8aab66a8d2854b192062e7a4ae8207ed1ac1bf728b`.
  Bundled fonts и runtime DLLs находятся рядом с ним.
- Diagnostic rebuild receipt:
  `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/native-windows/native-ui-admission-fix-diag2/diagnostic-build.json`.
  Stable owned snapshot, canonical CMake object flags; заменены ровно 4 из
  79 archive objects (`at1_system_menu`, `gs`, `gpu`, embedded `gs_wgsl`),
  остальные body hashes/order подтверждены. Это **diagnostic scoped-object
  relink**, не поддельный canonical build receipt.
- Live refusal:
  `/home/xipong/agent-work-main/logs/agent-runs/at-ui-live-refusal2-17841d345ed54895a7bf1276b876acf9/kept/out/native.log`.
- Live positive screenshot:
  `/home/xipong/agent-work-main/logs/agent-runs/at-ui-live-native-positive-7beee4b37c1f4024ab5697c8ebf70286/kept/out/last-frame.png`.
  `native.log`, `scene.json`, `probe-receipt.json` в том же каталоге.
- Focused AOT receipt:
  `/home/xipong/agent-work-main/logs/agent-runs/at-ui-spr-fallback-green-2687d1611eba49b99bc8b3e7d4a30434/kept/out/native-system-page-checks.json`.
- Component receipts:
  `/home/xipong/agent-work-main/logs/agent-runs/at-ui-ct24-contract-1a6f304938eb478eb151d22b1b722c5b/kept/out/`.
- Rebuild log:
  `/home/xipong/agent-work-main/logs/agent-runs/at-ui-ct24-relink-5e332bb921d4488caabc6e46634f3284/kept/out/relink.log`.

### Осталось родителю после independent writers

По последующему scope stop после одного native pixel-positive; **не выполнены**
новый merged canonical build, gameplay edit/apply/return/reopen и packaging.
`config/runtime-text-binding.json` фиксировал pre-fix diagnostic baseline и
теперь намеренно stale: родителю capture(actual settled runtime) и guarded
refresh, затем обычный полный Windows builder. Не bless текущие параллельные
правки whitelist-ом и не выдавать diagnostic relink за финальную сборку.
Original PAK opened read-only, production userdata/config/save и input desktop
не менялись. Dummy audio не является проверкой звуковой fidelity.

## Dense raster submission / native captions

`Canvas` теперь разделяет логическую геометрию и плотность источника:

- `x/y/width/height` по-прежнему в исходных logical pixels; pitch/scissor/page
  accounting и правила guest target не масштабируются плотностью источника.
- **После** `rgba` добавлен `unsigned raster_scale = 1`. Старые aggregate
  initializers и default Canvas сохраняют прежний scale1 контракт.
- Разрешены только **1, 2, 4**; `rgba` — row-major
  `(width * raster_scale) × (height * raster_scale)`, straight RGB,
  alpha **0..128**. Максимум: **432×268 logical**, **1728×1072 raster**,
  **1 852 416 pixels / 7 409 664 bytes**. Неполный/избыточный payload,
  чужая density, overflow geometry и alpha129..255 отказываются до flush/upload.
- Legacy `paint(Glyph/Quad)` не меняет scale1 bytes; при dense Canvas читает
  свой прежний 24px alpha4 source в полном dense target. Это **не** новый
  outline rasterizer и не обещание дополнительной детали у 24px atlas.
  Outline/caption producer передаёт уже настоящий dense RGBA.

`draw_native_ui` копирует **весь** dense payload в прежний owned submit arena,
а `raster_scale` передаёт в parameter word12. Число invocations зависит только
от logical area и внутреннего GS `SCALE²`, не от source density. Ни caller
pointer, ни отдельная density-dependent queue/lifetime не добавлены.
Preceding uploads/batches по-прежнему идут через `flush_all()` до canvas;
HD/rendered/decode/hwcache notifications используют прежние logical bounds.

`native_ui_source` в **полном production `gs.wgsl`**:

- При `SCALE == raster_scale` каждый реальный dense texel попадает в свой
  внутренний framebuffer sample. При увеличении — center sampling, без blur.
- При `SCALE < raster_scale` — точное bounded box integration. Пересечения
  считаются целыми в единицах `1/SCALE` source texel, включая **4→3**.
  Не более **4×4** texels на sample; усредняются premultiplied RGB/coverage,
  затем RGB возвращается в straight domain. Alpha и RGB округляются к
  ближайшему целому (ties вверх). Transparent hidden RGB не загрязняет края.
- Последующий signed-floor `/128` source-over не изменён. Alpha0 сохраняет
  все destination bytes; CT24 всё ещё пишет только RGB и сохраняет физический
  high byte через существующий format-aware storage. Никакого postprocess AA.
- Старый explicit `PS2_GS_SHADER`, имеющий только прежний `native_ui`, остаётся
  доступен для scale1; dense request отказывается, если shader не объявляет
  `native_ui_source`. Override без `native_ui` по-прежнему даёт GS fallback.
  Наличие общего rasterizer для `native_ui::available()` не ослаблялось.

### Focused evidence

- `tests/test_native_ui.py`: **4 passed**, GCC ASan/UBSan. Geometry/admission —
  **90 checks**, включая scales1/2/4 и maximum dense payload; GIF ordering —
  **13 checks**; exact production submission/Arena/params/dispatch slice —
  **187 checks**. Проверены owned copy после изменения/уничтожения producer,
  arena growth с сохранением старых payloads, отказ без queue mutations,
  logical notifications и старый shader scale1 fallback. Clear/reuse здесь —
  CPU arena boundary, **не** отдельная игровая hard-reset приёмка.
- `tests/test_gpu_present_ack.py`: **4 passed / 3 subtests**, GCC ASan/UBSan;
  sync и оба async submit modes, прежние present/ACK controls сохранены.
- Complete production `gpu.cpp` с `tests/shader_startup_cpu.cpp`:
  **758 assertions passed**, strict GCC ASan/UBSan, fake C API only.
  Изначально внешний `test_shader_startup.py -k production_selection` остановился в
  **другом existing integration slice**: извлечённый `init_for_window` не
  объявлял `submit_native_ui` и `at1_system_menu::rasterize_pc_glyph`.
  Parent исправил fixture, добавив контролируемые callbacks и проверку их
  регистрации только после успешного primary GPU startup. Повторно выполнен
  затронутый integration case: **1 passed / 9 subtests**, GCC ASan/UBSan;
  native, SDL, WM failure, unsupported target, mirror, software, GPU failure,
  headless и external. Production `gs.cpp` ради fixture не менялся;
  полный startup suite этим точечным повтором не заявляется пройденным.
- **Настоящий Windows WGPU/Vulkan**, AMD Radeon RX 6800 XT: полный production
  WGSL module и `native_ui` pipeline compiled/executed при GS scales **1..6**.
  **60 cases на scale, 360 positive cases**, **0 mismatches / 0 API errors**.
  Для каждого сравнивались **все 32 KiB × SCALE²** framebuffer samples:
  density1/2/4, CT32/CT24, varied alpha, opaque colored dense grid,
  transparent hidden color, checker coverage, last-texel-only ink,
  full/clipped scissor и crossing64×32 page boundaries.
- Private shader controls действительно красные: старый logical-pixel repeat
  при SCALE4 — **32 mismatching cases**; nearest-only reduction при SCALE1 —
  **32**, при SCALE3 — **16**. Они не заменяли production shader.

Повторяемый малый offscreen GPU gate (без игры, окна, audio/input):

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-ui-dense-wgpu \
  --keep out/native-ui-wgpu.json -- \
  /home/xipong/agent-work-main/scripts/agent-python -B \
  tests/run_native_ui_wgpu.py --red-control
```

Runner использует существующие Windows compiler/WGPU DLL без установки/копии
SDK и process-local DLL search path; memory/swizzle leaf извлекается verbatim
из `gs.cpp`, весь shader остаётся неизменённым в positive cases. CPU submission
slice отдельно проверяет настоящий payload/parameter writer. Это доказательство
пиксельного bridge, **не** linked-game caption/font/outline/visual-quality QA.
Полная Windows сборка/игра/новый PLAYER оставлены родителю после sibling writers.

Compact retained evidence (от workspace root):

- `logs/agent-runs/at-ui-dense-final-6674dc69e7244596a71e7617f55edfeb/kept/out/`
  — CPU geometry, GIF и submission JSON.
- `logs/agent-runs/at-ui-dense-wgpu-4d4b1d039ea040c68f414bd02abb29aa/kept/out/native-ui-wgpu.json`
  — actual GPU positive/RED rows, exact input hashes, unchanged-input receipt.
- `logs/agent-runs/at-ui-dense-gpu-tu-fa45a92d470241189620ab6a0965f345/kept/out/gpu-startup.json`
  — complete GPU TU CPU fixture; не whole startup suite.
- `logs/agent-runs/at-ui-dense-startup-1d25580afed04957b15e09aa79c5cb20/receipt.json`
  — preserved startup integration-slice failure.
