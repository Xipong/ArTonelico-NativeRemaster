# Native RU: safe-area balloon и западное многоточие

## Канонический ремонт и граница

Ремонт находится в `at1_text_overlay.*`, `at1_font_raster.cpp`, story compiler и text instrumenter. Runtime/GS/presenter, UI/name adapters, ISO, HD pack, исходный сценарий/перевод и опубликованные архивы не редактируются. Новый native package по-прежнему **AT1RU03**, не новый протокол. Actual Windows game acceptance при 1920×1080 и 1280×800 остаётся владельцу интеграции.

### Почему длинная реплика уходила за экран

Путь: source record → original copy → `13f2e8` derived pointer → `132af0` measure с обоими proportional advance seams → `132e54` extent → `13e7bc` → `13f9e4` balloon layout → `1401e0` → `119060` frame-list draw; затем `13e864` получает text origin и `13e894…13e8b8` рисует тот же text object. 20 безопасных line-array indices не являются экранным пределом.

Native `13f9e4` сначала разрешает mode/anchor, smoothing/shake, margins и размеры. В common style0 name branch `13fec0…13ff78` дополнительно поднимает origin на24, увеличивает height на24/до минимум78, настраивает header и native tail records. Свободные anchor modes13/15 берут authored position; общего ограничения конечного body+name+tail по нижнему краю там нет. Поэтому увеличение measured height перевода меняет низ рамки, но не гарантирует, что он находится в640×448. Увеличение backbuffer не меняет эту арифметику.

**Новый PRE `001401E0`, word `02c0202d`, `unit_0010.cpp`:** `fit_dialogue_balloon` работает после этих native решений и до frame list/pointer capture. Он допускает только опубликованный proportional slot из пяти, текущие immutable layout bytes, настоящий caller return `13e864`, его text-origin output `r19=sp+160`, common style0 descriptor `58efe0 →4177b0`, scale100. Он объединяет actual body bounds, трёхчастный header, неизменную name ink область116×24 и включённый прямой tail sprite по реальным offsets/dimensions. Минимальный перенос объединённой композиции в **[8,632]×[8,440]** применяется одновременно к `r6/r7` и двум словам text origin. Body/header/tail relative placement, w/h, font metrics, text bytes, native typewriter/VM и portrait/splash не меняются. Fitting balloon не переносится.

Покрыты common tails0/1/2/3/5/7: нижний tail2 и прямые боковые3/5; header/name0/17 проверены в executable cases. Добавлены **mirrored tails4/6** при original horizontal flip, unit global X/Y scale и zero rotation (source/native proof ниже). Это значения tail selector, **не** разрешение body styles4/6: body по-прежнему только style0. Другие body styles/scale, дополнительные transform flags и text-label record8 остаются без синтетической геометрии, на прежнем native пути. Если сама доказанная композиция больше safe area, адаптер явно завершает с ошибкой `pagination/layout required`, не обрезает и не уменьшает шрифт. Это не реализация произвольной пагинации.

Common template `4177b0` содержит kinds14/25/0/0/3/0/3/0/15 и terminator, **не отдельный portrait record**. На приложенных кадрах видна нижняя каменная foreground-плашка и обрезанные за ней тела персонажей. Это само по себе не доказывает viewport clipping или отсутствующий artwork: точное различение asset-internal crop и foreground occlusion требует отдельного sprite/layer consumer, не этого template. Здесь artwork не придумывается и не дорисовывается. Пропавшие за viewport буквы/нижняя рамка — другой, исправленный здесь класс. Для авторской картинки сохранять aspect-preserving fitted viewport, не растягивать и не выдавать framebuffer большего размера за layout fix. Existing wide layer и его X/inverse mapping остаются отдельным owner.

## V16f: actual story-room evidence и ремонт диагностического reader

Первый actual V16e trace14399..14401 показал18 `no_packet` rows, а не отсутствие sprites: настоящие112-byte packets лежали в EE scratchpad `0x70000000..0x70003fff`, который RAM-only observer не читал. Native `memory.hpp::fast` подтверждает этот отдельный16KiB domain. Канонический observer теперь читает только доказанные RAM/scratchpad spans, не пишет Cpu/RAM/SPR и сохраняет прежние unsupported/refusal cases. Он закрывается explicit `finish_diagnostics` через host run_session scope: window host завершает процесс `_Exit`, который не вызывает static destructors. Нового public/AOT header нет. Native Windows/Linux CPU отдельно проверили scratch boundary refusal и explicit close перед настоящим `_Exit`.

Analyzer сохраняет atomic `[gs-raw]` record даже после чужого неполного stderr prefix; все348rows учитываются, не344. Несколько markers на одной строке — явный отказ. `session_end` footer принят отдельно от неизвестных reasons. Для112-byte branch original128050 копирует только projected slots0/1; slots2/3 остаются raw diagnostic bytes, не расширяют active bounds. Final analyzer module17tests PASS; прежний missing-header compile error исправлен в production include, affected coordinator3tests PASS без повторения неизменившихся checks.

Actual V16f RU/HD1280×800/internal2×/normal-clock14402-frame capture: exit0/noAOT,18source packets и348GS primitives, настоящий footer session_end/records18, parser issues0,18tuple correspondences ссовпадающими attr/TEX0/RGBA/FST. Все18 сопоставленных bbox целиком внутри actual scissor0..639×0..447. EE/render clocks не соединялись равенством. Final RGB1280×896 побайтно совпал сV16e, SHA `56b2c2023033c262f1bacdcc676546168daf9a01cfb9076a7a63a5574580a136`.

На просмотренном кадре перила визуально закрывают нижнюю часть персонажей; текст «Лайнер / Отец!!» и рамка внутри кадра. Сопоставленная geometry не свидетельствует о viewport crop. Pixel-level foreground/asset-alpha intent и все остальные сцены этим не сертифицируются; оснований растягивать/сдвигать artwork не получено. Analysis status ok относится к корректности чтения trace, а не к полной scene/pixel coverage.

Actual capture: `logs/agent-runs/at-v16f-story-composition-b35d96d5594c431ba51f46ba63534506/kept/out/scene-evidence.zip`. Предыдущие partial reports/no-footer и helper refusal сохранены как исторические failures. Свежий final inspection находится в run `at-v16f-room-inspection-bound-*`.

## Ограниченный discriminator композиции (runtime V16e)

Ошибочный crop по кадру с перилами не установлен. Artwork, viewport fitting и порядок слоёв не менялись. Добавлены два согласованных **read-only диагностических выхода**, выключенных по умолчанию:

- `native/at1_desktop_pointer.cpp::art_trace_body` использует существующий PRE128728 после проверки retail binding/исходного instruction word, **до** battle-owner/target фильтров. Поэтому неподтверждённая принадлежность к врагу не скрывает story/foreground sprite. `PS2_AT1_ART_TRACE=<новый native path>` и обязательный `PS2_AT1_ART_TRACE_FRAMES=first:last` выбирают явный decimal interval. Файл создаётся exclusively (`wbx`), существующий файл не заменяется. Верхний предел4096 rows, буфер64KiB, закрытие на конце interval/limit/process exit; footer не объявляет полной scene coverage.
- JSONL сохраняет EE clock, точный PC/stack/return ancestry, source part и его dimensions, projected64bytes, candidate112/176-byte packet целиком, writer endpoint и projector result. `projected_matches` сравнивает native XY copies. `candidate` **не** emission certificate; неизвестная source word/форма остаётся unsupported, отсутствие поддержанного packet не выдаётся автоматически за доказанный cull. Включая диагностический путь, Cpu/RAM не изменяются.
- `runtime/src/gs/gs.cpp::trace::raw_draw` добавляет ungrouped `[gs-raw]` JSON к существующим `PS2_TRACE_DRAWS=first,count` + `PS2_TRACE_VERTS=firstPrimitive,lastPrimitive`. Старые `[gs-draw]`/`[gs-vert]` сохранены. Для каждой выбранной primitive до4096 records пишутся raw XY/Z/UV/RGBA/STQ bits, actual context XYOFFSET/scissor/texture/clamp/alpha/depth/blend/framebuffer и draw-filter admission. Это submission evidence, **не** конечный depth/alpha/pixel visibility verdict.

EE clock, render-frame sequence и acknowledged displayed image — разные domains. Их нельзя соединять равенством номера. Сопоставлять native packet и GS vertices/state в выбранном диапазоне; при нескольких кандидатах сохранять неоднозначность. Полные native XY/UV + actual GS clip/state позволяют отличить геометрию за scissor, ограниченный UV и последующую foreground composition; текст balloon template сам этого не доказывает. Классификация конкретной комнаты требует соответствующего scene capture, здесь её ещё нет. Подробное логирование меняет timing и не подходит для performance score.

`tests/test_native_art_trace.py`: **3 PASS**. Linux и настоящий native Windows проверяют disabled/invalid interval/existing-file refusal/normal close/4096-row limit, corrupt source и wrapping stack, сохранность Cpu/RAM и точные raw GS поля. Отдельный exact-retail multipart projector/packet-builder CPU witness выполняет видимый quad, quad за нижним448 и настоящий native cull: первые два сохраняют candidate packet, третий не выдумывает emission. Это source/CPU evidence без игры, GPU и видимого ввода.

### Offline-анализ NEW trace

`tools/inspect_art_trace.py` читает только новый native JSONL и ungrouped `[gs-raw]` log; игра/GPU не запускаются. Пример от корня workspace (output должен быть новым):

```sh
scripts/agent-python -B projects/ArTonelicoNative/tools/inspect_art_trace.py \
  --art /path/to/art.jsonl --gs /path/to/runtime.log --output /path/to/inspection.json
```

Отчёт `AT1_ART_INSPECTION01` сохраняет source dimensions/ancestry, projected и packet bounds, исходные UV words и masked GS UV. Поддержаны проверенные112/176-byte PACKED layouts: TEX0/RGBA + UV/XYZ2, sprite либо triangle strip; другие layouts явно unsupported. Native XY использует source bias1728/1824, **GS XY — только фактический XYOFFSET**. Actual inclusive SCISSOR преобразуется в bbox intersection и integer raster-bbox sample limits по `raster.cpp`; это не triangle coverage и не pixel visibility. Ordered XYZ/UV после масок `gs.cpp::packed_one/vertex` сопоставляются по topology, без равенства EE/render clocks. Все tuple-кандидаты сохраняются с line/index; совпадение attr/TEX0/RGBA и active fixed-UV отмечается отдельно, не превращает candidate в emission/attribution certificate.

Поздние bbox-overlap candidates ограничены тем же render frame/монотонным сегментом и draw-filter admission. Depth, alpha, blend, фактическая foreground identity и displayed-image binding остаются unknown; оригинальный artwork defect не объявляется. UV extrema/CLAMP/TEX0 сами по себе не доказывают внутренний crop/содержимое atlas.

Пределы по умолчанию **на каждый input**:4096 records,64KiB/line,200000 lines,64MiB; дополнительно16384 tuple links и1024 overlaps. Достижение producer/parser/output limit, неверные records, unsupported layout и отсутствующий/несогласованный native footer видны в отчёте, не скрываются усечением. GS raw footer не имеет; EOF не означает полноту. Exit0 — разобранный bounded input без диагностических проблем, **не** scene acceptance; exit2 — сохранённый partial report, exit1 — I/O/arguments/output refusal. `--max-*` задают явные меньшие бюджеты; `--max-rows` не допускает больше4096.

`tests/test_inspect_art_trace.py` повторно использует retained exact-retail producer rows и Linux/Windows actual raw-writer CPU outputs из `at-art-trace-cpu-646a817b127b4859b8cc8bcfae8e2ddf`. Дополнительные GS correspondences, clipping/mask/ADC/ambiguity/limit boundaries явно synthetic; они не выдаются за реальную scene emission. Focused CPU-only команда: `scripts/agent-storage run --task at-inspect-art -- scripts/agent-python -B -m pytest -q -p no:cacheprovider projects/ArTonelicoNative/tests/test_inspect_art_trace.py`.

## Mirrored tail4/6: точечное расширение native safe-area

**Наблюдаемый дефект:** старый fitter при enabled record4/6 сразу возвращался. Exact retail layout + настоящий kind3 packet consumer воспроизвели 24 overflowing cases из32; после исправления все32 внутри safe area. Это не новая попытка сжать текст или вписать целую игровую сцену.

| Tail selector → record/resource | Исходные dimensions | Доказанный consumer |
|---|---|---|
| tail4 → record6 `4178d0` → `410d2c` | 43×39 | `13f9bc` включает record6; kind3 по `968110+3*4 →116710` |
| tail6 → record4 `417870` → `410d40` | 82×64 | `13f9d4` включает record4; тот же kind3 |

`1401e0` передаёт **общий draw root** в `r6/r7`; `119060` переводит его в native GS fixed domain (`+1728/+1824`, `<<4`). `1163b0` обходит исходные48-byte child records. Kind3 `116710` устанавливает horizontal flip через `113900`, добавляет signed child+4/+6, затем идёт через `114788→114764→113e98`. При unit scales и zero rotation финальный `11449c…114720` сохраняет **положительные XY dimensions**, а flag1 разворачивает **U**, не X endpoints. Следовательно, union использует тот же `root + child offset + resource width/height`, а не отрицательную ширину или mirrored origin. Общий перенос root и двух слов text-origin уже существовал; исправлено только включение двух доказанных child records в этот union.

Проверки unit scales — exact float32 words `56e288/56e28c == 3f800000`; rotation `a7a78c` допускает ±0; record+16 должен быть0 (исходный horizontal-only selector). Иные transform states возвращают false **до каких-либо записей**. Existing slot/layout/caller/retail ELF guards, исходное instruction word `02c0202d`, header/name размеры и safe area остаются прежними.

**Focused evidence:** `tests/test_native_mirrored_balloon.py` + `native_mirrored_balloon_test.cpp` выполняют actual text instrumenter, прежние native measure/extent/name/layout/tail routines и original `119060→1163b0→116588→116710→114788→113e98` до реальных80-byte packets. Auxiliary original units0004/0005/0006 имеют фиксированные SHA pins. Сохраняются original indirect table load/dispatch, UV и XYZ arithmetic. Unknown edges trap. Только texture/cache/state boundaries контролируются; **draw остальных body/header/name records в новом packet fixture пропущен**, их layout исполняется, а прежняя packet closure остаётся отдельным доказательством. Ни GS, ни окно/игра не запускаются.

- Новые **2/2 PASS**: Linux deterministic metrics + actual no-window Windows GDI с bundled font; по32 multiline cases с names0/17, tails4/6 и четырьмя anchors, плюс два fitting-short no-op.
- В каждом случае весь body/header/text/tail получает одинаковый минимальный delta. Все9 frame records побайтно неизменны, w/h и measured text extent неизменны; в actual mirrored packet меняются **только XY** на этот delta, U/V/Z/colour/tags побайтно сохранены. Horizontal U inversion проверяется отдельно.
- **10 unsupported/foreign conditions** в каждой lane оставляют целиком Cpu/RAM неизменными: body style1, scale99, active label8, другой caller, unpublished slot, global X/Y scales, rotation, другие transform flags, observe-only.
- Общий helper дополнительно проверен прежним focused deterministic native gate: **96/96 PASS** + ellipsis/cache/original2279/count/completion. Font producer/compiler/wire bytes не менялись: прежний161-tile GDI regression не инвалидирован и повторно не запускался.
- Real-GDI пример tail4: root `(602,399)→(282,288)`, text `(620,436)→(300,325)`, tail quad `(909,465)…(952,504)→(589,354)…(632,393)`, body315×152 неизменен. Tail6: root `(602,399)→(243,288)`, tail quad `(909,409)…(991,473)→(550,298)…(632,362)`. Это native consumer coordinates, не оценка по screenshot.

Receipts/geometry diagnostic (от корня workspace):

- RED: `logs/agent-runs/at-mirror-red-ec2f48530b9d44d489db24d410737373/kept/out/ru-presentation/native-mirrored-receipt.json` — 8/32 inside до исправления.
- GREEN: `logs/agent-runs/at-mirror-green-8458b006f43e4b5c93b6c1415d16cfa0/kept/out/ru-presentation/{native,windows}-mirrored-{receipt,rows}.json`.
- Visual: в том же GREEN directory `{native,windows}-mirrored-geometry.png`. **Диаграмма actual captured coordinates, не retail artwork/game screenshot**; gold body, purple header, blue measured text extent, red actual kind3 quad, green safe area. Before/after просмотрены.
- Shared-helper gate: `logs/agent-runs/at-mirror-common-6604dbacf567417c92664b06aaabd0a8/kept/out/ru-presentation/native-receipt.json`.

**Остающийся art seam:** просмотрены реальные V15 `at-ux15-smoke-40b7b652d7554e3d90ffa431a5b57611/kept/out/FHD-noHD.png` (бой) и `1280-HD.png` (комната с foreground-перилами). Перила закрывают нижнюю часть персонажа во втором кадре; по этим framebuffer captures нельзя установить потерю физических pixels в asset либо ошибочный viewport/layout intent. Отдельный splash/foreground draw root, child origins и active layer/texture bounds в этих captures не записаны. Поэтому новый art fix не выдуман; полная splash/foreground композиция и все сцены **не приняты**. Existing widescreen kind3 compensation остаётся отдельным, не изменённым owner — это расширение native safe-area, не объявление общего wide packet acceptance.

**Текущий handoff:** изменён только production `native/at1_text_overlay.cpp` (SHA256 `242c913159f98c3c1e9435f02f9b679f6577345b012de52d9af4fbaf5d385cf2`). Перенести canonical файл в новый согласованный runtime build и обновить source bindings/adapter-source receipt. Hook roster всё ещё9, тот же PRE1401E0; instrumenter и generated callback bytes не менялись, новых units/hooks/CMake/data packages не требуется. Public header/font APIs и F0A0 не менялись. Parent сохраняет порядок **text safe-area → pointer capture → original instruction** и выполняет один combined build/actual smoke; здесь runtime staging/game/window/GPU QA не выполнялись.

## Западное многоточие без подмены японского глифа

Прежний compiler отдавал typed U+2026 как strict CP932 **8163**. Это существующий японский FontList/cache key: он шёл мимо частного GDI пути и имел midline dots. Менять глобальный8163 нельзя — японские строки/accepted original characters используют тот же key.

Добавлен **U+2026 → F0A0** (strict CP932 PUA U+E05F как wire code; authored PUA запрещён). ASCII95 mapping/API не меняется. `VIRTUAL_PUNCTUATION` отделён от `VIRTUAL_ASCII`, collision guard охватывает все96 private pairs. Public additive helpers:

```cpp
std::uint16_t translated_glyph_cp932(char32_t scalar);
char32_t translated_glyph_scalar(std::uint16_t pair); // 0 для original/unowned
```

Story dialogue lowering сохраняет исходный Unicode/corpus и выводит один ordinary native glyph на U+2026, а не три точки/три typewriter operations. Original8163, Japanese/fullwidth glyphs, opaque controls/Hymmnos/VM не переписываются. `--legacy-fullwidth-ascii` сохраняет прежнее8163.

### UI и EVD choice labels: тот же private punctuation owner

`compile_native_ui_text.py` использует общий `VIRTUAL_PUNCTUATION`; actual V3 choice producer в `compile_native_text_overlay.py::compile_package` больше не отключает western ellipsis для choices. UI admission/scalar и font-metric keys используют `translated_glyph_scalar/cp932`, а U+2026 включён в finite prewarm domain даже при отсутствии многоточия в исходном `.at1ui`: поздняя generation-bound choice не должна зависеть от набора текущих menu labels. Новой таблицы glyph codes, версии пакета, public API или hook не добавлено. Старые8163-пакеты совместимы и остаются японским native glyph, не становятся западными автоматически.

Focused `tests/test_native_ui_text.py` проверяет compiler → actual `.at1ui`/V3 `.at1ru` admission с exact ELF/RPK → generation-bound choice publication → original AOT measure/draw/count/fast-forward/completion. Synthetic source-bound fixture copies содержат начало/середину/конец U+2026 в трёх UI labels и трёх choices; production UI prewarm/metric-key branch исполняется с controlled font backend (advance20 у U+2026). Проверяются measured width, original8163 без owned metric, IM/CR/%s preservation/template deferral, exact unknown-F0A1 refusal в обоих loaders, authored-PUA rejection, generation expiry, неизменность EVD/VM/options/NULL/result и observe-only Cpu/RAM. Это CPU/cache-hit packet evidence, **не** повторный GDI/GS/game acceptance; неизменённый font owner использует прежнее evidence ниже.

Выполнено **3/3 PASS** для focused selection:

```sh
scripts/agent-storage run --task at-ui-ellipsis -- \
  scripts/agent-python projects/ArTonelicoNative/tests/test_native_ui_text.py \
  UITests.test_source_package_and_refusals \
  UITests.test_ellipsis_compiler_and_choice_producer \
  UITests.test_native_ellipsis_ui_and_evd_choices
```

Исторический whole UI run при параллельно изменяемом prompt owner дал **diagnostic: 3 PASS / 1 FAIL**, точный failure `additional certified prompt kept old sprite`; этот failure сохранён. После завершения обоих writers parent выполнил stable combined `test_native_ui_text.py`, `test_native_input_prompts.py`, `test_desktop_pointer_coordinator.py`, `test_battle_desktop_pointer.py`: **8 PASS /12 subtests PASS**. Outer storage wrapper завершился1 из-за неверного keep-path `out/ui-ellipsis`; это retention failure, не test failure, и не новый GREEN wrapper. Тесты повторно не запускались. Исходные focused receipts и source-bound sibling evidence сохранены; правильные пути будущего keep — `out/native-ui-text/ellipsis/{source-receipt.json,native-result.txt}` и `out/native-input-prompts/{source-receipt.json,cpu-result.txt}`. Отдельно source guards полного opening package **1/1 PASS** (1256 dialogues,148 choices, один original no-op). Approved UI catalog и approved choice translations сейчас не содержат typed U+2026; они не переписывались ради примера. Для integration parent переносит canonical owners, выполняет свой runtime build/export и при необходимости recompiles `.at1ui` и V3 `.at1ru` из approved Unicode inputs в **новые** output paths. Existing payloads/frozen releases и runtime tree здесь не изменялись.

В actual bundled Mplus Rounded1c Medium, weight500/em20/baseline19, Windows GDI U+2026 сам тоже находится на midline: outline originY9, boxH4 (tileY10), advance20. Только **private translated U+2026** получает vertical placement с ink bottom у GDI period того же exact face. Actual horizontal outline/bearing и GDI advance сохраняются; итоговая ink Y15…18, advance20, native advance при D352 равен `floor(20*352/24)=293`. Это не per-string offset и не corpus replacement. Start/middle ellipses проходят тот же planner, measure/draw advances, cache upload и count/completion, что буквы.

`font_backend::rasterize(char32_t,const NativeFontConfig&,Tile&,string&,NativeGlyphMetrics*,int)` и старые public APIs сохранены. Original161 Russian/ASCII tiles и metrics побайтно совпали с frozen legacy GDI control, включая pen0/1, fixed/proportional modes. Name-only upward shift/outline не меняется.

## Проверки и evidence

`tests/test_native_ru_presentation.py` + `native_ru_presentation_test.cpp` используют actual exact ELF/AOT, **реальный text instrumenter** в свежем owned tree, исходные native measure/extent/layout/name/tail routines. Boundary `119060` здесь захватывает готовый frame-list endpoint, не запускает GS; glyph/measure/count/fast-forward/completion исполняются native slices. Renderer/opacity/selected screen-parameter boundaries контролируются; unknown edges trap. Это не скриншот новой игры и не новый полный packet-renderer acceptance.

Выполнено:

- **3/3 PASS**, в том числе actual no-window Windows GDI с bundled font + native consumers.
- По96 long/bottom/top/left/right cases в deterministic Linux и real-GDI Windows lanes; native w/h сохраняются, body/header/direct tail и весь measured text находятся внутри safe area, текст переносится ровно на тот же delta. Есть original overflowing RED control и fitting-short no-op. Проверяется fitted mapping обеих requested output sizes без изменения guest layout.
- Automatic-wrap и сохранённые authored CR в пятистрочном long fixture; start/middle/sole/spaced ellipsis, один native glyph на U+2026, actual transformed post-glyph draw advance совпадает с measure, leaf upload/dirty, все2279 original FontList keys inert, fast-forward/completion.
- Exact font regression **2/2 PASS**; original161 tiles/metrics SHA256 `74c87edb72e94a65b81aef793018589d99fadf2e7783b3698d360419af4a23f2`. Локальное время benchmark не является новой гарантией startup performance.

Широкий legacy overlay suite не объявлен новым GREEN: до остановки были21 completed PASS, Windows package/cache campaign не завершилась. Она остановлена в пользу установленного пользователем early-prototype cadence; новых полных кампаний не требуется. Достаточный handoff gate здесь — focused3/3 + неизменившийся font161 control2/2; parent выполняет один combined build и actual smoke.

Компактные receipts:

- `logs/agent-runs/at-ru-present-final-f6f51457f9624b1f979949d11adf10a4/kept/out/ru-presentation/{native,windows}-receipt.json`.
- `logs/agent-runs/at-ru-font-regress-27275cee7ea645edb03c53e9e4bb3826/kept/out/font-raster/receipt.json`.

Команда для нового focused gate:

```sh
scripts/agent-storage run --task at-ru-presentation -- \
  env WINDOWS_CXX=/path/to/installed/clang++.exe \
  scripts/agent-python projects/ArTonelicoNative/tests/test_native_ru_presentation.py
```

Все generated game excerpts остаются только в private temporary run, не в SOURCE.

## Точное подключение родителю

1. Stage перечисленные canonical files и заново **скомпилировать story `.at1ru` из неизменённого approved Unicode overlay**. Старый пакет с8163 не становится западным от замены renderer. UI `.at1ui` и choices остаются совместимыми со своим прежним owner.
2. Regenerate text transform из exact raw generated tree: roster теперь **9 hooks**, новый `1401e0` принадлежит `unit_0010.cpp`; текстом меняются5 units вместо4. Полные original source words по-прежнему проверяются. Entry/label уже присутствует, новая game function/entry discovery не нужна.
3. Обновить parent source maps/cache binding/affected-unit inventory для нового0010 и изменённых canonical bytes; не редактировать старые producer receipts или V13/V14. Downstream exact inverse/pins для text output должны допустить ровно новый PRE1401E0 callback+include, а не произвольный hash. Порядок final callbacks на **том же** label: **text safe-area → dialogue pointer capture → original instruction**. Иначе pointer увидит старый bbox. Остальной parent pipeline сохраняется.
4. Не менять source/public API font signatures, name baseline/outline либо common UI line scales ради сборки. Новые private punctuation helpers additive; требование подключать их в UI в этом scoped repair отсутствует.
5. После canonical/runtime equality и нового build проверить actual long Леард/Шурелия, bottom/side/short dialogue, border/header/tail, portrait/foreground composition, start/middle ellipses и pointer hit bounds при1920×1080 и1280×800. Оба запуска — aspect-preserving fit; no new refuses/AOT misses; JP default inert. Эта игровая приёмка здесь **не выполнялась**.
