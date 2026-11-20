# Native HD DDS: источник → ключ → on-demand DDS → compute sampling

## Фоновая загрузка пользовательского HD-пака

В оконном режиме один поток с пониженным приоритетом читает заголовок DDS,
базовый уровень и метаданные `.at1style` после первого совпадения ключа.
Рендерер использует оригинал, пока подмена не опубликована. Если исходные
пиксели подтверждены, нативный HUD может отрисовать их тем же путём.
Русские подписи и исправления арта обслуживаются сразу с прежним приоритетом.
Headless-прогоны и встроенное сравнение GPU-кадров читают DDS синхронно.

Одновременно допускается до 16 запросов. Подготовленные уровни занимают до
16 МиБ, с исключением для одного более крупного уровня в пределах бюджета
кэша. Рендерер принимает готовые результаты на границе игровых кадров до
4 МиБ за кадр. Более крупный уровень может пройти первым и занять весь бюджет
публикации. Уже загруженные текстуры продолжают обслуживаться действующим
лимитом WGPU-буфера. `streamed` и `queue_full` в `[native-hd]` считают
опубликованные фоновые результаты и запросы, отложенные из-за полной очереди.

Потоковое чтение с оригиналом на время ожидания и разбивка поступления
текстур по кадрам адаптированы из подхода
[BozoEngine](https://github.com/TheBozos/BozoEngine/blob/1bb96345552e0d91d3632bf45f5e5c7b8b0d5bcf/docs/texture-replace.md).

## Повторное использование DDS в памяти GPU

PLAYER хранит проверенные DDS-блоки от 4 КиБ в отдельном буфере (не больше
16 МиБ, дополнительно ограничено лимитом адаптера). Первый submit загружает
исходные байты как раньше и сохраняет копию на GPU. Следующий submit с тем же
выбранным ресурсом, поколением и точным содержимым пропускает этот диапазон
загрузки с CPU. Перед отрисовкой его восстанавливает GPU-to-GPU копия в прежнюю
арену. Шейдер, приоритеты паков и проверки исходной GS-текстуры не изменены.

Если места нет, кадр всё равно получает исходную полную загрузку. Смещения
переиспользуются только после передачи предыдущего submit в упорядоченную
очередь; загрузка состояния очищает кэш. Диагностическая CPU-копия арены остаётся
полной. В логе `[native-hd-gpu]` поля `resident_hits`, `cold_copies` и
`host_upload_bytes_skipped` считают записанные копии и пропущенные байты, не FPS
и не подтверждение вывода. На GPU всё ещё есть копирование в арену, не
zero-copy выборка из кэша.

## Статус и границы сдачи

В собственном WGPU compute painter есть настоящий consumer replacements. Native indexed-путь проверен в игре: внешний pack в ранней сцене и два RU battle DDS без внешнего HD. CT32 hashing добавлен в общий V16k и проверен native CPU-fixture; это не отдельное доказательство всех CT32 draws или всего пака. Старые external-GS matches не считать native evidence.

Исходный image и HD-пак не изменяются. Полная сборка и игровые прогоны выполняются одним владельцем; source-only fixtures и наблюдения игры различаются ниже.

`P=/home/xipong/agent-work-main/projects/ArTonelicoNative`

`R=/home/xipong/agent-work-main/builds/ArTonelicoNative/private/runtime-desktop-v2`

Runtime base: `5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`; поверх уже изменённого V13 worktree. Весь `git diff HEAD` включает прежние работы других владельцев, не только эту задачу.

## Конфигурация

- **`PS2_NATIVE_TEXTURES`**: абсолютный UTF-8 путь Windows к существующему каталогу `replacements` либо его родителю с дочерним `replacements`. На Windows путь строится через `std::filesystem::path(std::u8string)`; не через локальную ANSI codepage.
- Пусто/не задано: HD выключен, shadow/CLUT/pack cache не выделяются, `HAS_HD=false` специализирует старую shader-ветку.
- Явный неверный/относительный/недоступный/пустой pack root, symlink или дубли нормализованных ключей: `[native-hd] config error`, exit failure; не тихое отключение.
- Только собственный compute painter. `PS2_GPU_HW=1` и старый custom shader без `HAS_HD` при явно включённом pack отвергаются.
- Не читать `PS2_PCSX2_GS_TEXTURES`, не включать `PS2_GS_BACKEND=pcsx2`. Родитель отдельно обновляет launcher `textures=` для native renderer.
- Имена, serial и исходные файлы пака не переименовываются/не модифицируются. Регионные legacy-имена нормализуются по прежнему контракту `index_hd_pack.py` и `pcsx2_replacement_key.hpp`.

## Реальный consumer

### Coherence и hash

`gpu.cpp → at1_hd_gpu.inc → at1_hd_textures.cpp`:

1. `hd_locate` пользуется настоящими `fmt_words` + `g_swizzle` native renderer, т. е. тем же адресным контрактом, что `addr` в WGSL. Второго swizzler нет.
2. После `queue_pre` upload идёт в 4 MiB CPU shadow вместе с **побитовой известностью** каждого native word. Учитываются lead bits, частичные IMAGE, PSMCT24/8H/4HL/4HH masks, координатный/4 MiB wrap. `gs::memory()` не читается.
3. CLUT load после разрешения конфликтов копирует ровно предыдущий historical slot и обновляет текущие 16/256 entries по CSM/CSA/COU/COV/CBW. В request хранится **конкретный slot**, а не последняя глобальная палитра. CPSM16/16S + TEXA/AEM разворачиваются перед palette hash; alpha остаётся raw GS.
4. Дроу инвалидирует CPU-known биты консервативно по записанным colour/depth pages **после** планирования текстур этого batch. Собственное framebuffer/depth overlap внутри batch отвергается **до** выбора HD.
5. Local copy сначала сохраняет coherent source snapshot, потом пишет destination с DIR и тем же ограничением native scratch. Известные uploaded-only pixels остаются известными; неизвестные/GPU-written источники не сертифицируются копированием. State load сбрасывает certification; повторные uploads восстанавливают её.
6. `replacement_stream.hpp` формирует точный индексный поток пяти pack PSM: T8/T4/T8H/T4HL/T4HH. Полные T8/T4 используют native raw blocks, small/masked/region — полезные индексы. CT32 поддержан отдельно: полные уровни — raw 8×8 GS blocks, small/current-region — little-endian rtx32 stream. Текстура и, только для indexed, выбранная развёрнутая CLUT хешируются настоящим XXH3, затем существующий key helper строит нормализованное имя.
7. Memo ограничен 2048 source descriptors и общим coherent revision. Это консервативная инвалидация, а не обещание оптимального времени hashing: изменение другой upload/CLUT области может вызвать повторный hash.

Ни TBP→key aliases, ни угадывания по названиям/serial, ни sync readback на draw нет. Неподдержанные PSM, TW/TH>10, реально включённые game mip chains, неизвестные source/CLUT биты и feedback остаются на native texture. Mip chain определяется по **сырым TEX1**, поэтому `PS2_MIPMAP=0` не притворяется доказательством base-only replacement key.

### DDS и lifetime

- При init читаются **только имена**: максимум 100000 записей directory traversal; оригинальный pack не preload-ится.
- DDS читается только после точного key hit. Поддержаны legacy DXT1/3/5 и явные DX10 BC1/2/3 UNORM, одиночная 2D texture, до 8192 на ось. Header, mip extents, caps, exact payload length проверяются. sRGB/typeless/premultiplied/arrays/cubemaps не конвертируются молча.
- LRU хранит compressed **base-level** blocks, максимум **64 MiB**; rejected DDS memo ограничен числом индексированных файлов. Нет общего RGBA decode пака. Единовременный DDS intake ограничен 128 MiB; coherent-copy scratch — до 2 Mi логических pixels.
- Для GPU исходные compressed blocks копируются в **существующий immutable per-submit data arena** и дедуплицируются по полному ключу в пределах submit. Дополнительных bindings, TextureCompressionBC feature, GS DLL/устройств/текстурных абстракций нет.
- HD payload ограничен 32 MiB на submit и половиной соответствующих granted buffer limits с запасом в arena; нехватка места — native fallback, не перезапись in-flight allocation.
- Поэтому eviction host LRU не может менять уже записанный draw: command/job владеет копией payload до собственного submit, далее lifetime обеспечивает существующая WebGPU queue/buffer ordering. Общий GPU-inflight scheduling не менялся.

### Sampling

- 40-word native setup ABI и `word 24` (native decoded offset) сохранены. Отдельная таблица — 8 слов/setup, указатель в raster param **10**, `~0u` означает отсутствие.
- `Setup.hd` WGSL указывает только на эту metadata. `sample_hd` выбирается **до** native `floor`; `hd_uv=(gs_uv-current_origin)*HD_size/source_size`.
- Manual BC1/2/3 decoder читает compressed blocks из storage data. Каждый HD tap применяет repeat/clamp/region clamp/region repeat с сохранением дробной позиции; bilinear `-0.5` применяется на HD сетке, не на PS2 сетке.
- HD-selected sprites не проходят native point snapping и native last-pixel coordinate clamp, которые иначе схлопнули бы 4× detail. Coverage остаётся native; неприсвоенные/text/glyph sprites сохраняют старую ветку без изменения.
- Возвращается готовый RGBA, без повторного CLUT lookup и без преобразования alpha 255→128. У реально прочитанных BC3 файлов пака opaque alpha — 128. TCC/TFX, fog, alpha/depth tests, blend/masks/writeback остаются у существующего shader owner после sample.
- Первый срез принимает только целый положительный upscale на обеих осях, `HD_size >= source_size`. Odd/non-integral mapping отвергается, не растягивается с ложным claim.

## Диагностика

`[native-hd] indexed=... budget=... (no preload)` — только intake.

Ограниченные первые 16 `load key=... size=... BC...` — успешное чтение DDS; первые 8 DDS refusals — причины. Каждые 300 frames и на `stats()` печатаются накопительные:

`lookup`, `hit`, `load`, `draw`, `reject`, `cachebytes`, `incoherent`, `unsupported`, `bad_dds`, `evict`.

- `hit`: exact indexed filename/key найден, даже если DDS затем неисправен.
- `load`: DDS успешно прочитан/проверен и принят в host cache.
- `draw`: primitive с реально назначенным HD arena payload, включённый в записываемую raster dispatch. Это **не** GPU-completion/pixel-coverage counter и не визуальное доказательство.
- `reject`: неподдержанный/некогерентный/непомещающийся случай; обычный pack key miss не является ошибкой.

## Изменённые/добавленные файлы и staging

### CT24/high-index bitplanes

#### Source digest lifetime cache

После включения корректных high-plane lookups установлен повторный expensive
source hash при CLUT-slot/global-revision churn. Source digest теперь отделён от
текущего palette hash: bounded2048 source descriptors зависят только от native
layout/current source region и фактически прочитанных streaming callbacks pages.
Каждая страница отслеживает content **и validity** low24/HL/HH generations.
Upload/data change, invalidation, copy/reset/reconfigure обновляют владельца
соответствующих bits. T4/T8 raw blocks иCT32 требуют всех planes; high-index
formats — своих. Palette/TEXA/CSA/current historical slot по-прежнему вычисляются
для текущего запроса, DDS availability и raw alpha не менялись.

RED24 реальных смен CLUT-slot+low24 churn на стабильной256²T4HH:1,572,864
лишних source locate/read,10,388µs. GREEN0 повторных reads,68µs (Clang).
Focused2530checks прошли Clang иGCC ASan+UBSan; bitplane planner/writes/masks
тоже прошли. Покрыты partial/data/validity changes, plane isolation, rawfullword,
unknown/changed copy, wrap, reset/reconfigure, currentCLAMP, mip refusal и2048
cache bound. Это CPU-only измерение, не игровой FPS или закрытие timeout.
Evidence: `at-sourcehash-red-2759d76eca764d7482d362bb14cd0eee`,
`at-sourcehash-freeze-clang-b3db2305495f404daab6a3cc455b2e4c`,
`at-sourcehash-freeze-san-b7e7f24d688d433aaf216148dc4fb24e` (receipts/stdout/stderr tails).

После реального V16k key-hit и неудачной видимой замены исправлены две причины:
planner сопоставляет не только страницы, но и возможные читаемые/записываемые
биты; `Consumer::invalidate(lo,hi,mask=~0u)` сбрасывает только записываемые planes.
CT24 иZ24 сохраняют верхний байт по фактическому shader owner. Поэтому low24
не отменяют T8H(high8), T4HL иT4HH(high4), но CT32/Z32 и неизвестные записи
консервативно пересекаются. Обычные T4/T8 raw-block keys требуют полных слов.

`known_bits_` хранит безопасную постраничную OR-сводку validity, чтобы очередная
low24-запись пропускала high-only страницы без полного word walk. `known_words_`
остаётся точным; revision меняется только при изменении validity. Копии/reset,
wrap/unknown source и исторические CLUT guards сохранены. Два raster callers в
`gpu.cpp` передают фактические framebuffer/depth PSM; unknown callers оставляют
default full mask. FBMSK отдельно не ослабляет conservative write mask.

Focused RED на старом planner/coherence воспроизведён с actual address geometry
1300/1180; Clang GREEN85+172+34assertions, прежний5-format invalidation и
shader/staging contract. GCC ASan+UBSan прошли новые три фазы; Clang sanitizer
runtime отсутствует, ничего не устанавливалось. No-HD ordering57/hazards10
assertions прошли. Это CPU evidence; actual visible-header acceptance — отдельно.
Freeze: `at-bits-freeze-69d99f96003f41e7bc9c069437f8b809/kept/out/native-hd-bitplanes-handoff.json`.

Изменены только runtime:

- `R/runtime/src/gs/gpu/gpu.cpp` — HD command-order hooks, raw request side table, config/stats, sampler specialization; отдельно device-loss callback/guards ниже.
- `R/runtime/src/gs/gpu/gs.wgsl` — metadata consumer и HD sample branch.
- `R/CMakeLists.txt` — **только** добавление `runtime/src/gs/gpu/at1_hd_textures.cpp` в существующий GPU `target_sources(ps2runtime ...)`.

Новые канонические файлы, **уже staged байт-в-байт** в `R/runtime/src/gs/gpu/` под тем же basename:

- `P/native/at1_hd_textures.hpp`
- `P/native/at1_hd_textures.cpp`
- `P/native/at1_hd_gpu.inc`
- `P/native/at1_hd_xxhash.h`

Дополнительные обязательные локальные зависимости final source:

- Неизменённый `P/src/pcsx2_replacement_key.hpp` → **добавлен** `R/runtime/src/gs/gpu/pcsx2_replacement_key.hpp`.
- Канонический `P/native/at1_hd_replacement_stream.hpp` staged как `R/runtime/src/gs/gpu/replacement_stream.hpp` и входит в source binding/export. Текущий header с CT32: `29e6436e6be216e2a3dc1fb862161d5f0ff43bfc3b5543b9f47cc183a6d1bb8e`.
- `P/native/at1_hd_sampling.wgsl` — канонический sampling fragment, его точные байты вставлены в полный runtime `gs.wgsl`; отдельный runtime include/embed не нужен. Тест проверяет совпадение, production embed уже читает весь `gs.wgsl`.

`at1_hd_xxhash.h`: standalone xxHash **0.8.3**, BSD-2-Clause, сохранён полный исходный license header. Vendored узко из ранее имеющегося `private/gs-source/.../3rdparty/include/xxhash.h`; **final build/runtime от sibling GS paths не зависит**. SHA256: `17973c0dc49d9854ca26caa191f0e12f7a424b68858d9a78de3860d959d85e4b`. Лицензию включить в binary source/license inventory родителя.

Новые tests:

- `P/tests/native_hd_cpu.cpp`
- `P/tests/native_hd_sampling_cpu.cpp`
- `P/tests/native_hd_device_lost_cpu.cpp`
- `P/tests/test_native_hd.py`

Изменён `P/tests/test_gpu_upload_batch.py`: ровно одна дополнительная compile input dependency на `at1_hd_textures.cpp`, чтобы прежний fake-CAPI test runner продолжал линковаться. Старый `gpu_upload_batch_cpu.cpp` и presentation/font/text tests не менялись.

Этот документ: `P/docs/native-hd-textures.md`.

Никаких новых external include paths/CMake packages. Родитель регенерирует reviewed patch/bindings, exact source archive и exporter inventories после объединения; старые V13 bindings/releases этим task не переписывались.

## Выполненные проверки

Все compiler outputs/fixtures — через `scripts/agent-storage`, временные деревья удалены wrapper; остались compact run receipts.

```bash
# Полный Clang CPU/fake-CAPI suite + read-only intake supplied pack:
/home/xipong/agent-work-main/scripts/agent-storage run --task at-hd-pack -- \
  env AT1_HD_READONLY_PACK=/mnt/c/Users/Cosmi/Downloads/ps-2-c-00000-ar-tonelico-sekai-no-owari-de-utai-tsuzukeru-shoujo-japan-ps-2-classic/SLUS-21445/replacements \
  /home/xipong/agent-work-main/scripts/agent-python -m unittest discover \
  -s "$P/tests" -p test_native_hd.py -v

# GCC ASan + UBSan, без повторного чтения исходного pack:
/home/xipong/agent-work-main/scripts/agent-storage run --task at-hd-final-san -- \
  env CXX=g++ AT1_HD_SANITIZE=1 \
  /home/xipong/agent-work-main/scripts/agent-python -m unittest discover \
  -s "$P/tests" -p test_native_hd.py -v
```

Результаты:

- **PASS, 6/6** Clang: настоящие native upload/cache/CLUT/local-copy/planner functions через существующий fake C API; modes **0/1/2**.
- **PASS, 5/5 + 1 deliberate skip** GCC ASan+UBSan: тот же code path; readonly pack case не выбирался повторно.
- **321 assertions/run × modes 0/1/2**: 25 native index-stream fixtures (5 PSM × full/small/X/Y/current clamp); independent native-memory/palette hash oracle; CSA/CSM1/CSM2/CPSM16/16S/TEXA/AEM; historical slot; partial bits, wrap, state invalidation, coherent/unknown-source copies, actual planner/arena/dedup/draw, same-batch feedback refusal, LRU budget/eviction/reload, DDS/refusal/config.
- **48326 sampling checks**: механическое CPU lowering точного production WGSL fragment против отдельного C++ BC oracle для 1000 блоков каждого BC формата; raw alpha, signed wrap/clamp/region modes, HD bilinear half-texel, current region origin, две разные HD точки внутри одного native texel. Это проверка arithmetic, **не** WGSL compiler/GPU acceptance.
- **Supplied original pack read-only**: настоящий native normalizer проиндексировал **4807** ключей; один реальный **1024×1024 BC3 DDS** прошёл parser/decode. `lookup=0 draw=0` в этом intake test: игровой hash match не подменяется индексированием.
- Прежние no-pack bulk/ring/hazards/ordering/aspect fake-CAPI cases — **PASS**, включая threaded modes 0/1/2 и полное native VRAM comparison.
- Прежний `test_gpu_present_ack.py` — **PASS 2/2**, включая positive sync/async и lost-token mutant.
- Прежний `test_shader_startup.py` — **PASS 6/6, 288 assertions**.
- Полные `gpu.cpp` + `at1_hd_textures.cpp`: Clang C++20 syntax, `-DPS2_GPU -ffp-contract=off -Wall -Wextra -Werror -Wno-missing-field-initializers` с существующим shared WGPU include — **PASS**. Последнее предупреждение suppression относится к прежнему DisplaySource initializer, не к HD.
- `git diff --check` — **PASS**.

## Отдельное узкое изменение: device loss

По дополнительному поручению родителя `gpu.cpp` теперь задаёт `deviceLostCallbackInfo` с **AllowSpontaneous**. Callback публикует atomic terminal flag и bounded reason/message; не вызывает WGPU, не бросает exceptions и не выполняет teardown. CallbackCancelled/FailedCreation не отравляют живой renderer. Owner перед submit/acquire/configure/present/worker handoff проверяет flag и завершает процесс с failure, **не** переключаясь в другой GS.

CPU fake-CAPI проверил пять production owner входов (`submit`, `configure_surface`, `present`, `present_again`, `post::run`) и настоящий busy submit worker с зарегистрированным atexit drain. Terminal owner использует `std::_Exit(EXIT_FAILURE)`: обычный `exit` на worker запустил бы его собственный atexit drain и повис в ожидании самого себя. Callback ignored-reason controls также пройдены.

Это **не исправление первопричины Vulkan loss** и не защита от loss/race уже внутри CAPI. Batching, лимиты frames-in-flight и submit scheduling не рефакторились. Длительный paced GPU run остаётся у родителя.

## Production-интеграция v14

Родительская Windows-сборка v14 прошла actual WGSL/Vulkan запуск: 14 400 кадров,
22 DDS load, 117 207 назначенных HD draw, `bad_dds=0`. В парном no-HD/HD кадре
того же EXE/ввода у перил 488 из 500 исходно однородных 2×2 ячеек получили
внутренние цветовые различия; соседний фрагмент стены остался побитно прежним.
Обводка имени и обычный текст визуально читаемы. Это подтверждает нативные
замены и fractional sampling в этой сцене, не покрытие всех 4807 файлов.

Канонический stream-header теперь `native/at1_hd_replacement_stream.hpp`;
`tools/build_windows.py` и `tools/package_port.py` проверяют полную группу из
шести runtime mirrors и единственную встроенную копию sampling WGSL. PLAYER
требует точный `native_hd` producer stamp; SOURCE и standalone ZIP verifier —
полный комплект canonical/staged файлов и xxHash BSD notice. Исходный пак
не входит в дистрибутив. `--textures ... --renderer native` персонализирует
только PLAYER INI; прежний вызов без renderer сохраняет legacy PCSX2 выбор.

Первая реализация HD заметно дороже no-HD: первый 14 400-frame probe занял
350.381 s, контроль без HD — 74.216 s; оба выполнялись с пересекающейся другой
GPU-нагрузкой, поэтому это не изолированный FPS benchmark. Постоянного GPU
texture cache пока нет. Не обещать 60 FPS, ускорение либо полное игровое
покрытие; HD отключается пустым `textures=`.

## Дальнейшее покрытие (не условие уже подтверждённой первой сцены)

1. Расширять настоящий CLUT/game-mip coverage: отвергнутые PSM/mips/feedback сохраняют оригинальную native картинку; первая сцена не означает 4807/4807 coverage.
2. Отдельно принимать следующие меню/FMVs/battle, alpha/TCC/TFX/clamp seams и полный игровой маршрут.
3. Измерить изолированные steady-state hashing/upload/BC compute затраты; отдельно проверить стоимость GPU-to-GPU копий и реальную экономию на пользовательском паке.
4. Проверить длительный paced GPU run при повышенном внутреннем масштабе и установить первопричину device loss. Terminal guards не являются исправлением самой потери устройства.

## Help TIM → native key: source-only freeze

### Исправленная source identity

`work-next/help-routing.json` — прежний authoring receipt, не authority для структуры loader record:
его `descriptor_va=0040f750` указывает на **flags**, а поле `resource_id=127` взято из
следующей записи. Настоящий record начинается **`0x40F74C`**:

| Поле | VA | Значение |
|---|---|---|
| texture ID | `40F74C` | `0x7E` (126) |
| flags/type bytes | `40F750` | `0x00636301` |
| path pointer | `40F754` | `0x94C4E0` → `res/HELP/HELP_TIM_encount_01.tim` |

Реальная registry начинается `0x40F230`, её pointer находится в `0x56E14C`;
records `[id, packed flags, pathptr]`, stride12. Прежний authoring receipt связывает
help selector0 с этим первым path; native dispatch sprite1037→texture ID126 ещё
требует наблюдения. Привязка path→TIM bytes верна, числовой ID сдвинут на1.
Новый test связывает record целиком с ELF, а не угадывает ID из имени.
Прежние authoring receipts и originals не переписывались.

Private input: `texture-localization/tim-inventory/sources/r0554-mroot.tim`,
TIM8 256×256, SHA256 **`7972a68bd1b2261bfbe8f68bc8f96502ebe8d2c394b2eac0e0e2a0f5c45122b1`**.
ELF SHA256 **`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`**.
Selected generated input берётся только из V16j `build-receipt.json`;
`unit_0002.cpp` и диапазоны функций связаны хешами в test receipt.

### Что исполнялось, а что не доказано

CPU witness исполняет **неизменённые original AOT bodies**:

- `0010A3A8` TIM parser; original loader `0010CAA8` вызывает его с flags=3 для
  non-TIM2. Palette branch `00109C24`, reorder `00109798`, power-of-two copy
  `00108E58`, setup `0010A234`/`00109FAC` сохраняют **PSMT8 / CPSM16**, TBW4,
  TW8/TH8, index upload256×256 и palette upload16×16.
- Реальный constructor `0033E018` здесь является наблюдаемой **границей аргументов**,
  не исполняемой DMA/GIF функцией. Его args затем подаются в production native
  upload/shadow/CLUT/XXH3. Guest allocator/free/memcpy контролируемые; неизвестные
  edges и каждый удалённый fallthrough trap-ятся. Это не allocator или game-loop proof.
- Для данного TIM palette имеет 1 zero entry и ни одного STP bit. CPSM16 alpha
  зависит от фактических TA0/AEM/TA1. В fixture явно выбраны TA0=128/AEM=1/TA1=128,
  currentCLAMP=0, no mips, ELF-default palette callback `*(u32*)0x58EBA8=0`.
  Эти значения **не объявлены наблюдённым help draw-state**.
- Полученный exact fixture key:
  **`7a3c5b93298b9b3d-24391f87fedbe778-00002213`**.
  Это native VRAM-block + historical expanded CLUT key, не hash PNG/TIM/upload bytes.
- Отдельно исполняется настоящий T8→CT32 leaf **`0010AABC → 00109798 → 0010AB24
  (PEXT5) → 0010A8AC`**, присутствующий в общем original `0010BFC8` conversion path.
  Его CLUT input — уже native compound layout, **не raw linear TIM palette**.
  PEXT5 переносит STP в alpha128, не применяет TEXA и не делает все nonzero opaque:
  у этого all-STP-zero asset получаются alpha0. Поэтому он **не подмена indexed help route**.
  CT32 fixture key **`59c9e35c3282ab54-00002200`**.

Оба exact-key DDS в witness — временные **синтетические marker DDS**, не перевод.
Они проходят locale-only lookup/load и настоящий `plan_hd`/immutable arena/draw counter;
не подтверждают пиксели GPU. Provisional help PNG не превращались в DDS.

### Минимальное изменение consumer

До изменения `Consumer::hash` безусловно отвергал любой PSM с palette_entries=0,
хотя normalizer/key adapter и PSM-независимый BC shader уже принимали CT32.
Добавлены только `stream_color32_level` и выбор CT32 stream в существующем hash owner.
CT32 не читает CLUT/CPSM/TEXA; не ослаблены битовая coherence, currentCLAMP, raw TEX1
mip refusal, feedback/page guards, copy/reset invalidation или UV mapping.
CT24/16/16S/depth всё ещё refused, не aliases к CT32. Нормализатор сам по себе
не доказывает наличие этих runtime hash producers.

Для non-block-aligned current X region сохранён буквальный byte-offset контракт
прикреплённого PCSX2 `GSTextureCache.cpp::HashTextureLevel`: pointer прибавляет
`rect.left-block_rect.left` **байт**, не четырёхбайтовых pixels. Witness независимо
строит rtx32 block rectangle/pitch и сравнивает выбранные bytes. Это compatibility
с данным pinned producer, не рекомендация новой UV арифметики.

`Request`, `at1_hd_gpu.inc`, sampling WGSL, JP/default/no-pack и DATE24 не менялись.
Live runtime mirrors и sealed generated units не изменялись; staging/build у parent.

### Targeted gates

```bash
scripts/agent-storage run --task at-help-freeze \
  --keep out/help-native-source-receipt.json --keep out/frozen-15-native-keys.json \
  --keep out/help-v16j-red.json -- env AT1_HD_BASELINE_RED=1 \
  AT1_HD_BASELINE_SOURCE="$PRE_CT32_SOURCE" \
  scripts/agent-python -m unittest discover \
  -s projects/ArTonelicoNative/tests -p test_help_texture_native.py -v
```

Clang CPU suite: **5/5 PASS**. Original help source → native keys/planner,
7 CT32 full/small/current-region variants (including unaligned X and region-repeat),
coherent/unknown local copies, partial CT24 validity refusal, unknown historical CLUT,
feedback/reset/immutable arena, unchanged old indexed/history/hash-abort/LRU modes0/1/2;
**15/15 прежних keys exact** и locale-only delivered DDS readback;
**48326** unchanged WGSL arithmetic checks; no-pack bulk/ring/hazards/ordering/aspect.
Immutable V16j RED: тот же T8 help key проходит, CT32 точно отказывает.

Отдельно **PASS ASan+UBSan**, original help/CT32/planner fixture, 65898 checks.
Clang18 instrumentation использовала уже установленный GCC libasan/libubsan:
`CXX='clang++ -fno-sanitize-link-runtime -Wl,--no-as-needed -lasan -lubsan -Wl,--as-needed'`
с `AT1_HD_SANITIZE=1`. GCC не компилирует существующий `ps2/vu.hpp` из-за
Clang-specific `__builtin_elementwise_min`; Clang compiler-rt отсутствует. Это
локальные test flags, не модификация SDK/runtime. DATE24 CPU pytest: **1040 cases,
0 mismatches**; первоначальный unittest invocation не собрал pytest functions,
результат `NO TESTS RAN` не считался acceptance.

Parent actual24000-frame evidence `at-texture-command-route-f7af3dc28874439b8799ee08170c452a`
подтверждает working paletted locale-only path: `r2355-m11`/`r2355-m12`, два
delivered DDS load. В144 grouped rows f22999/23000 только PSM13/1B/24/2C,
**ни одного CT32**; встречается T8/CPSM16 256²/TBW4 с TA0=80/AEM=1/TA1=80,
но это не source binding именно help. Для уже работающих15-pack keys исправлений
и aliases не добавлено.

### Минимальный remaining capture request — не новый collector

Нужен **один выбранный help bitmap draw**, а не ещё один общий inventory/бой без UI:
topic0/page0 `Эンカウント`, selector0; либо один заведомо показанный command label
для уже существующего15-pack. Отсутствие hits до появления command/HUD labels
не доказывает matcher defect.

1. Parent фиксирует сам screenshot help page и render frame F. Для source binding
   достаточно одного bounded guest observation в **`002CCDE4`**: H=`r16`,
   topic=`s16(H+9816)`, page=`s16(H+9818)`, table=`u32(H+9824)`,
   selected=`s16(table+topic*80+page*8+12)`, P=`u32(H+7424)`,
   sprite=`u32(P+496)`, image-selector=`u16(P+536)`. Для requested case ожидаются
   0/0/0/1037/0. Read-only observation, без изменения flags/state.
2. Переиспользовать **`PS2_TRACE_DRAWS=F,2`**. Для известного first primitive N
   выбранного quad добавить **`PS2_TRACE_VERTS=N,N+1`** для `[gs-raw]` raw
   TEX0/TEX1/TEXA/CLAMP и UV/STQ: только два primitives × два frames, не весь бой.
   Без TRACE_VERTS остаются grouped `[gs-draw]` и лишь первый primitive группы.
   Не задавать `PS2_DRAW_RANGE`/`PS2_DRAW_SKIP`.
   Trace F показывает примитивы, которые попадут в screenshot F+1 или позже;
   это render submission domain, не EE clock и не presented-ack.
3. Если transfer уже был до F, одна дополнительная bounded source observation
   на **`0010CB10`** (после parser, `r17`=descriptor) именно для
   descriptor path `desc+40` указанного asset: сохранить descriptor bytes0…319
   и palette callback `u32(58EBA8)`. Это даёт actual PSM/CPSM/TBW/TW/TH,
   original TEX0 `u64(desc+32)`, source pointers `u32(desc+96/100)` и packets
   `desc+112/208`. Последние адреса не использовать как replacement identity.
   При необходимости runtime snapshot только source extent и512-byte CLUT,
   не полный ELF/RPK/VRAM dump. Callback ненулевой — отдельная обязательная identity.
4. По `[gs-raw]` выбранного quad воспроизвести текущие clamp/mip/TEXA и **этот**
   historical CLUT, затем сопоставить native key/locale DDS. Старый
   `PS2_DUMP_TEXAT` читает software memory/current CLUT и при GPU-primary не
   является coherent key witness. До этой проверки fixture keys не добавлять
   aliases в pack и не заявлять caller/UV acceptance.

Новый generic logger не оставлен. Полная Windows-сборка, GPU, input и game run
в этом lane не выполнялись.

### Наблюдённый help draw и граница bitmap-перевода

В отдельном игровом прогоне на копии agent-owned карты открыт штатный Help,
topic0/page0/selector0. Stable-object read-only snapshot связал H=`0x15B8440`,
table=`0x891280`, sprite1037, selector0 и descriptor=`0xAE8860` с исходным TIM.
Индексы65536B совпали с оригиналом; CLUT512B — с его palette после swap bits3/4,
callback0. Это наблюдение объектов, не PC-event попадание в parser.

Реальный quad137: **PSMT8H**, TEX0=`0x20158e0621b11a00`, CPSM16/TBW4/256²,
TEX1=CLAMP=0, TEXA=`0x8000008080`, UV0.5→256.5. Header-derived T8 key из
CPU-fixture не является ключом этого draw. Реконструкция по этим данным даёт
`55e4aabff99014c7-24391f87fedbe778-0000221b`; это пока не наблюдённый
coherent-shadow lookup. Не добавлять его в перевод лишь ради положительного hit.

Parent просмотрел реальный кадр и сам TIM: **в encounter-gauge illustration нет
японских надписей**. Верхняя инструкция и список тем — отдельные font-glyph
draws; заголовок `ヘルプ` — другой atlas (`MENU_MOJI3`, в15-pack есть `Справка`).
Данный TIM не требует RU DDS. Не считать все107 help illustrations текстурами
с японским текстом и не перерисовывать их без проверки содержания.

В полном холодном V16k прогоне с15-pack заголовок остался японским: у реального
`MENU_MOJI3` primitive43 формат **PSMT4HH (2C)**,128²/TBW2/CPSM32,
TCC1/TFX0/CSM0/CSA0, UV0.5,46.5→68.5,71.5, CLAMP=TEX1=0. Он покрывает
подготовленный rect[0,46,69,25], но header-derived key исходного PSMT4 ему
не соответствует. Это конкретный data-routing defect, не повод ослаблять
coherence или подбирать alias поTBP. Content-derived format variants создаются
через настоящий native upload/CLUT/hash из тех же source indices/palette;
DDS artwork и UV не меняются. Сам EXE для такого исправления не пересобирается.

Фактические pixels156704 opaque output pixels совпали с TIM без расхождений.
Прозрачный256² canvas и UV сохраняются: quad уходит до guest y461 при scissor448,
но это не основание обрезать исходную текстуру или менять artwork.
Evidence: `at-help-handoff-c344eafd605642259950c002bd346f0c/kept/out/help-source-bound.zip`;
полный checkpoint/card — `at-help-bound-2778012e250348f987bb0d5c63ab203f/kept/out/help-evidence.zip`.

Optional RED требует сохранённый pre-CT32 `.cpp` (SHA6b1f20c50d41538375b2c78b2b0ed56384234a62f908b84792771f3e54bc1f80),
а не текущий runtime mirror. `AT1_NATIVE_BUILD_RECEIPT` выбирает точный generated
input для fixture; обычный build cache miss больше не останавливает сборку.
