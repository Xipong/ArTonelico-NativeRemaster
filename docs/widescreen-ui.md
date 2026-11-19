# Hor+ с исходными пропорциями dialogue/font и frame-tagged FMV

> Историческое описание преобразования XYZ-пакетов. Текущие source stores
> сохраняют оригинальные значения; host renderer применяет проекцию к своей
> геометрии. Source witnesses остаются полезны для атрибуции, но описанные ниже
> записи изменённых координат больше не выполняются. См.
> [native-widescreen.md](native-widescreen.md) и
> [native-ui-coordinates.md](native-ui-coordinates.md).

## Доставлено и ограничение режима

`at1_widescreen` сохраняет доказанный Hor+ world core из [widescreen-research.md](widescreen-research.md), но теперь исправляет **конечные X обеих вершин** выбранных native UI primitives. Не изменяет только origin, ширину готового мира, общий GS renderer или FontList advance.

Титульный экран — отдельная авторская 4:3 композиция: [title artwork and selector](widescreen-title.md) описывает её центрирование в 16:9 без растяжения, обрезания или смены проекции мира.

Доказанный scope теперь включает **common style-0 named balloon**: body `0x410dd0` + fill `0x410e84`, трёхчастную name-frame `0x410d80/94/a8`, native name-image table `0x40ff80…0x410c50` и обычный нижний tail `0x410d54` (также прямые боковые tails `0x410d2c/40`). Восстановлен и исполнен реальный draw closure для settled/anchor-0 формы, соответствующей синему named Lyner balloon. Native font batch/cache-miss и frame DAR movie marker сохранены. Это **не полный классификатор HUD/menu/portrait/art**; другие styles, mirrored tail consumer и отдельные portrait scenes не сертифицированы. Родитель сохраняет wide pointer gate до integration inverse mapping и нужного shape/lifecycle admission. Не включать эксперимент как безусловное «нормальное 16:9 всей игры» и не маскировать недоказанные сцены растяжением или whole-game 4:3 fallback.

Текущий focused named-balloon repair меняет только `native/at1_widescreen.cpp`, комментарий `.hpp`, новый `tests/test_widescreen_named_balloon.py` и этот документ. API/signatures и instrumenter не изменены: дополнительные precise seams для этой формы не нужны. **Не изменялись runtime/CMake/main/system/host/GS, build_windows.py, fastboot/pointer/recipe helpers**, private baseline generated и ISO/ELF. Игра, Windows executable, окно и GPU не запускались.

## 1. Исправлена конечная геометрия, а не origin

Native screen domain остаётся **640×448**. Нормальный 4:3 UI внутри широкого viewport получает:

```text
screen_x = 320 + 0.75*(native_x - 320) = 80 + 0.75*native_x
native_x = (4*screen_x - 320)/3
screen_y = native_y
```

Consumer уже добавил GS bias: `X = (native_x + 1728)*16`; центр320 соответствует **32768**, не1728 и не1824. Поэтому исправление reglist XYZ — заменить только low16 X на **`floor((3*X + 32768)/4)`**, сохранив остальные48 bits Y/Z. У packed GIF XYZ2 X/Y/Z находятся в отдельных32-bit lanes: там заменяется только X lane. Оригинальные UV, colours, PRIM, packet lengths, origins, scales, CPU registers/FPU/PC/RA/SP/budget и text/typewriter metrics остаются исходными. Для subpixel X rounding составляет менее одного GS fixed step; integer pixel endpoints отображаются точно.

Две боковые полосы имеют ширину по80 units прежнего640-domain: диапазон native0…640 становится screen80…560. При DAR16:9 множитель0.75 компенсирует относительное горизонтальное увеличение4/3, **не уменьшая world Hor+ expansion**. За краем авторской картинки модуль ничего не дорисовывает.

### Точные direct AOT seams

| EE store/site | Unit | Доказанный consumer / фильтр |
|---|---|---|
| `001149AC`, `00114A00` | `0005` | `1147e8`: sprite XYZ endpoints; `r17` — original sprite record. Допуск exact body/fill и name/tail families из §1.1. Включает corners `120e4c…120ef4 →114a28→1147e8`. |
| `00114E98`, `00114F14` | `0005` | `114ccc`: scaled sprite/fill XYZ; тот же resource filter, уже после original width/height/UV math. Через `1158f0` покрывает frame fill/edges и background. |
| `00120C90`, `00120C98` | `0008` | Native tiled-strip loop `120c80`: оба готовых XYZ, не изменяемые накопители `r17/r16`; original descriptor=`[sp+36]`, sprite table=`[descriptor]`. Не затрагивает одноимённые store expressions в других функциях. |
| `00131E28`, `00131ED8` | `000C` | Actual native font batch `131c2c`, reachable from `132150` typewriter/draw route; оба glyph endpoints после original per-glyph position/scale math. |
| `001329B4`, `001329C8` | `000C` | Packed GIF endpoints cache-miss rectangle `13288c`; только original caller return=`1320ac` в saved `[sp+48]` и source vertices=`58ded0/58dee0`. Другие coloured-rectangle callers не меняются. |
| **PRE `0014D554`** | `0013` | Movie-strip packet уже добавлен `111844`, следующая original call отправляет queue через `10694c`. Tag ставится **до submission**, не после завершения whole movie draw/player. |

Первые два world seams (`3424c0`, `1a24e8`) и два battle data-word остаются прежними. Code-word writes в guest RAM не заменяют AOT calls.

### 1.1. Source closure именно common named balloon

Reuse фактов из [native-dialogue-pointer.md](native-dialogue-pointer.md), а не bbox по screenshot: final layout `13fea0…1401e0` сдвигает named origin Y на −24, увеличивает height до как минимум 78, задаёт name-frame width `w−7`, name index `name_id−1` и original tail enable pattern. Затем **`1401e4 → 119060 → 1163b0 → 116588`** проходит все девять 48-byte records template **`4177b0`** до нулевого terminator `417960`. Original type-switch table находится в `968110`; сохраняются resident target load и вся исходная арифметика.

| Record / resource closure | Реальный native путь к уже существующим XYZ seams |
|---|---|
| 0: type14, body `410dd0…410e70` и fill `410e84` | `11700c`: original init `11fbf0` устанавливает descriptor byte+35=1; `11fdd0→120cec` рисует scaled edges, затем четыре corners `120e4c`. Fill рисуется отдельно через `1158f0→114ccc`. **Вся эта common body**, не только четыре corners, исполняется новым тестом. |
| 1: type25, name-frame `410d80`, `410d94`, `410da8` | `117d6c→123bd8`: оригинальный horizontal three-piece producer создаёт unscaled caps через `1147e8`, растянутую середину через `114ccc`. Не только root `410d80`: все три final resources должны пройти filter. |
| 2: type0, name-image table `40ff80…410c50` | `118b58→114a28→1147e8`. Ровно **165** 20-byte records, каждое изображение **116×24**; следующий `410c64` — sentinel `-1`, не ресурс. Native name_id выбирает index до low-level seam. Это pre-rendered name graphic, не glyph advance и не portrait. |
| 3/5/7: type0, прямые tails `410d40/410d2c/410d54` | Original switch `13f7bc…13f9dc` для tail5/3/2 включает соответствующий record. Затем тот же `118b58→114a28→1147e8`. Для common нижнего хвоста **tail2 → record7 → `410d54`**. Tail0/1/7 оставляет хвосты выключенными. |
| 8: optional type15 text label | Не portrait. В common fixture выключен, как в pointer contract; native body glyph route отдельно покрыт существующим font consumer test. |

**Portrait closure:** девять records этой формы имеют kinds `14,25,0,0,3,0,3,0,15`; за ними terminator. В данном native template **нет отдельного portrait draw/resource**, и `1401f4` возвращается вызывающему коду. Поэтому «починить portrait» здесь не означает допустить неизвестную texture family. Это не доказательство отсутствия любого portrait в любой другой сцене. Отдельные portraits остаются вне scope и не получают глобальную squeeze-компенсацию.

В новом filter только четыре явных диапазона с **20-byte alignment**: body/fill, три name-frame sprites, конечная name-image table, три tail sprites. Sentinel, gaps, соседние records и stack-копии не допускаются. UV/colour/scale/tile accumulators и CPU state не меняются. Для других paths: records4/6 type3 (mirrored side tails4/6) идут через `116710→114788→113e98`, **не через доказанные sprite stores**; этот consumer здесь не менялся и не объявлен исправленным. Также не расширяется прежняя isolated проверка tiled-loop `120c80` до утверждения о всех нестандартных nine-patch branches. Common native init выбирает отдельно доказанный scaled branch выше.

## 2. FMV: tag принадлежит содержимому кадра

Восстановленная цепочка обычного movie resource: `14ce04` проверяет decoded texture; при её наличии `14ceb4…14cebc→14d5d8→14d3d0`; strip construction `14d548→111844`, затем **`14d554→10694c`**. Она общая, не whitelist одного `AT_OP01.sfd`. EOF/no texture и unrelated IPU activity сами по себе не устанавливают DAR.

Именно **PRE14D554** выбран потому, что movie draw содержит несколько DMA submissions, wait/yield и может пересечь host frame boundary. PRE14CEC0 после return был бы слишком поздним: presenter способен уже принять movie pixels и открыть следующий кадр. Cleanup14D05C для DAR вообще не нужен; fastboot сохраняет своё отдельное доказанное значение этого seam.

### API родителю

```cpp
using namespace ps2::at1_widescreen;
auto &wide = session();
// Как раньше: только на cold boot, actual ELF bytes и original RAM.
if (!wide.bind_cold_boot(actual_elf_bytes, error)) { /* refuse wide */ }

// EE owner: открыть до сборки packets, принадлежащих конкретному новому кадру.
if (!wide.begin_frame(frame_id)) { /* refuse duplicate/stale/missing ownership */ }
// Original AOT выполняет world/UI hooks и movie_packet() перед movie submission.

// EE owner: запечатать именно содержимое этого frame/snapshot.
FramePresentation stamp = wide.finish_frame(frame_id);
// Передать stamp ПО ЗНАЧЕНИЮ вместе с соответствующими pixels/GS snapshot/token.
// Render owner использует DAR этого pending frame, а не читает session().
```

`FramePresentation` содержит `frame_id`, `aspect`, `ui_vertices`, `movie_draws` (счётчик **strip submissions**, не число movie files/whole frames).

- `hor_plus_16_9`: нового movie-strip marker в этом frame нет. **Не является admission certificate для всего UI сцены**.
- `native_4_3`: ordinary movie frame; presenter выводит **centered4:3**, без stretch/crop. Новые UI hooks после movie marker инертны, чтобы не сжимать glyphs повторно при4:3 presentation.
- `unsupported_mixed`: до movie marker в том же frame уже сжаты UI vertices; **не выдавать кадр как нормальный movie4:3 или нормальный wide**. Нужна source-proven pass composition; необратимо уже записанные vertices нельзя «исправить» сменой DAR.
- `frame_id==0`, `unchanged`: нет допустимого open frame/ошибка seal; не подставлять этот stamp другому frame.

Session **изначально disabled**; без bind все hooks инертны. Без `begin_frame` новые composition hooks инертны даже при bound projection core. IDs положительные и строго возрастают; bad begin/seal retire открытый tag. No hot-toggle/save-state/warm-reload policy из research остаётся обязательной.

**Parent frame transport:** привязать stamp к тому самому pending buffer/snapshot, который будет предъявлен. При asynchronous Vulkan readback/ack переносить его через тот же token до commit; не пересчитывать DAR по текущему EE состоянию, текущему `g_options`, следующему frame или позднему callback. Если повторно предъявляется прежнее содержимое framebuffer без нового draw, повторно использовать **его прежний stamp**, а не новый пустой EE interval. Не sealing каждый strip как отдельный финальный экран — CPU test искусственно делает boundary внутри submission только для проверки раннего tag. Никаких cross-thread записей `g_options.widescreen` и чтения mutable `Patch` с render thread.

Допуск4:3 здесь относится к обычному movie-strip consumer. Произвольный world+movie-texture composite, другой renderer или authored full-screen art не классифицированы этим API.

## 3. Pointer: explicit inverse в прежнем640-domain

В header доступны чистые helpers:

```cpp
native_ui_to_screen_x(x); // 80 + .75*x
screen_to_native_ui_x(x); // (4*x - 320)/3
```

После обычного fitted-viewport mapping pointer transport по-прежнему даёт normalized0…65535; screen X=`normalized_x/65536*640`, Y=`normalized_y/65536*448`. Только для **этого компенсированного UI слоя** применить inverse X, затем проверять native bbox. Либо перевести **обе** native bbox X-границы вперёд в screen domain. Не переводить весь host input/world в854×448 и не модифицировать controller remaps.

Например, native panel `[102,302)` становится screen `[156.5,306.5)`; Y не меняется. Поля screenX<80 и≥560 естественно дают nativeX вне0…640, их не clamp внутрь панели. Для half-open edges лучше сравнивать точные rational/fixed-coordinate bounds (GS floor), а не округлять inverse pointer к integer pixel. Revisions mapping/presentation и queued-input invalidation остаются у parent pointer owner; применение inverse само по себе не даёт права расширить named/tail/multi-slot lifecycle admission.

## 4. Composition с fastboot/pointer: ОБЯЗАТЕЛЬНО поменять порядок

Старый pipeline **`text → wide → fastboot → pointer` теперь законно отказывает**: fastboot строго pin-ит complete raw `unit_0013.cpp`, а wide добавляет movie submission hook в этот unit. Его guard не ослаблен и не менялся.

Минимальный корректный parent pipeline в свежих owned directories:

```text
text → fastboot → wide → pointer
```

`wide.snapshot(fastboot_output, elf)` / `wide.instrument(..., reviewed_binding)` допускают ровно два полных известных варианта0013:

| Вариант `unit_0013.cpp` | SHA-256 |
|---|---|
| raw text-ascii baseline | `793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2` |
| exact output существующего неизменённого fastboot helper | `959f371e560fb8feb4b1bbd700c65dcc567cef3686c0b1ce259551d5ac5467bb` |

Никакого generic удаления include/callback строк или доверия произвольному caller snapshot нет. Сначала complete-unit hash, затем exact seam witnesses; prior fastboot callbacks сохраняются byte-for-byte. Для этой версии output0013 hashes: **wide-only `376499b7fe2c6f061df909e6c64f9c42fbd02de65991f3d06163c7ecc6959ae0`**; **fastboot→wide `e05f9a9ab8698b419dd2ac54f7706d04c34499ab4ce94b70e9a8277214d2185d`** (порядок includes тоже входит в hash). У0013 fastboot меняет только `14c8bc`, `14cfe4`, inline`14cf00`, `14d05c`, wide — только PRE`14d554`. Если parent захочет сохранить прежний порядок, его fastboot owner должен отдельно реализовать **exact inverse одного PRE14D554+одного include**, проверить восстановленный полный raw hash, затем вернуть wide seam; не менять pin на произвольный свежий hash. Рабочая проверенная альтернатива без изменений fastboot helper — именно порядок выше.

Wide теперь пишет `0005/0008/000C/0013/0028/0090`. Dialogue-pointer владеет `000F/0010`, wide их не пишет: tested composition до/после wide даёт одинаковые конечные bytes всех affected units. Complete pins остальных новых consumers:

- 0005 `54a7949da91f9bf48d99fa5b0fcc4754b7656c11ed64c233ce1283999ef01c69`;
- 0008 `a83d52803315076f17d341923b2a6d2c9a44f2e7b81ad9cfee3adc287c77bbdc`;
- 000C `2b998140d4d3a91928c6cd25d1731558f7feaa15f116411f0733ab5b2d60cd68`.

Source identity: тот же exact JP ELF SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`, size9974324, PT_LOAD offset1000→VMA100000. Instrumenter и bind проверяют original instruction words новых seams. Private inputs: `private/retail-files/SLPS_256.04`, `private/generated/retail-2f0a3fe2-text-ascii`; generated bodies не сохранены в project source.

## 5. Проверки и оставшийся gate

Выполнено через `agent-storage run`, C++20, реальные private ELF/AOT и runtime headers:

```text
agent-python -m pytest -q --tb=short -p no:cacheprovider tests/test_widescreen_instrumentation.py tests/test_widescreen_named_balloon.py
44 PASS
agent-python tests/test_widescreen.py
2 PASS; 3D hits4097 / 2D hits4099
```

Регрессии исполняют production-transformed native consumers до actual RAM packet stores: десять frame/fill resources через оба builders; четыре настоящих corner placements; обе вершины tiled rows; два glyphs с original scale math; packed cache-miss rectangle и foreign-caller no-op. Полные packets сравниваются byte-for-byte, разрешено различаться **только X полям**; CPU ABI и metrics сохраняются. Проверены все65536 fixed X residues, mapping inverse, disabled/sealed/stale/missing frames, movie submission/no-render/EOF, native result continuation, mixed refusal. Movie transport test закрывает frame **внутри submission callback**, подтверждая отсутствие late-tag следующего кадра. CPU composition использует `text→fastboot→wide`, настоящий bound fastboot module остаётся `waiting_title`, story movie не получает skip. Все четыре complete transformed composition units проходят syntax check; dialogue-pointer composition сверяется в обоих порядках.

Новый named consumer test дополнительно исполняет original layout, весь список девяти records, actual type14 body с fill/edges/corners, type25 name-frame producer и type0 name/tail до **настоящих packet stores**. **24** сочетания (name0/1/17/165 × tail0/1/2/3/5/7), ещё все165 name-image records через полный builder; исходные packets против wide сравниваются byte-for-byte с единственным разрешённым отличием low16 X обеих вершин каждого primitive. Счётчик обязан совпасть со всеми реально полученными endpoints, поэтому пропущенная середина/name/tail не маскируется отдельным manual whitelist call. Сравнивается весь `Cpu`, включая FPU/PC/RA/SP/budget; full movie-tagged named draw не получает повторную компенсацию. Проверены foreign/misaligned/gap/sentinel/stack no-op controls. Auxiliary complete baseline units0006/0007/000F/0010 pin-ятся полными SHA-256 в тесте; omitted fallthrough boundaries имеют traps на исходном месте. Texture/cache/state-only callees — bounded stubs, ни один geometry/packet consumer common closure не подменён capture stub.

Историческое ограничение предыдущей итерации: fastboot suite дал **39 PASS / 1 FAIL** из-за старого `test_actual_text_widescreen_fastboot_composition_preserves_all_prior_bytes`, требовавшего порядокwide→fastboot. В текущем focused repair этот suite не перезапускался и parent-owned test не редактировался. Нужный порядок остаётся `text→fastboot→wide→dialogue-pointer→pointer`; прежний результат не является разрешением обходить hash guard.

Common settled style-0/anchor-0 named body + name + нижний tail теперь не имеют оставшегося непокрытого packet consumer в этом native closure; отдельного portrait resource в нём нет. Это **source/native-consumer acceptance**, не новый actual first-scene replay. Родитель сообщил о готовом builder integration и PASS свежих pipeline cases, включая `text→fastboot→wide→dialogue→pointer→recipe`; текущий repair сохраняет instrumenter, `VALUE_SITES` и include bytes без изменений, поэтому новый exact recipe inverse не требует миграции. Остаётся родителю stage этих module bytes, freeze source bindings и combined native build; EE frame begin/seal + immutable pending-frame DAR/ack и pointer inverse относятся к его integration acceptance. Другие styles/mirrored tails/portrait/menu/choice shapes исследовать отдельно только при соответствующей задаче. Затем **новое actual Windows/Vulkan A/B** того же scene/replay: неизменные central object и world Hor+ edges; normal glyph/frame/name/tail aspect; отдельный настоящий FMV centered4:3; bbox/pointer boundaries и async resize/ack. Счётчики и CPU packet PASS не заменяют визуальную приёмку. Runtime staging, source bindings и combined native build здесь не изменялись.
