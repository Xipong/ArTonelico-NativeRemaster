# Собственный native GS: ограниченный маршрут без внешнего PCSX2 GS

## Решение и границы

**Продолжать существующий WGPU compute painter, не писать новый GS и не переносить весь PCSX2.** Внешний GS остаётся явным fallback до игровых сравнений и настоящей native HD-подмены. Удаление DLL само по себе не исправляет FMV и не ускоряет EE/IOP/IPU. Собственный renderer всё ещё реализует семантику PS2 GS; это не перенос игровых сцен в новый высокоуровневый движок.

Проверенный изменяемый runtime: `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/runtime-desktop-v2`, base `5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`, с уже существующими project patches. `runtime-port` и `private/gs-source` не изменялись. Ни игра, ни окно/GPU device этим исследованием не запускались. Настройки launcher и основной runtime/host остаются владельцу интеграции.

Ниже `R` — `runtime-desktop-v2/runtime/src/gs`; `G` — `private/gs-source/third_party/src/pcsx2gs/pcsx2/pcsx2/GS`. Номера строк относятся к исследованным рабочим файлам, не к чистому base.

## FMV: что действительно установлено

На предоставленном screenshot вертикальные чёрные линии идут **внутри** белого поля BANPRESTO и пересекают буквы, а не только внешний контур. В исходных пикселях изображения на `y=320` тёмные колонки находятся в `x=722,758,794,830,866,902,938,974,1010,1046`: период **36 экранных пикселей**. Подобные линии видны и в других логотипах. Это регулярная решётка, не обычная размытость low-res видео. Из одного screenshot нельзя достоверно перевести период в PS2-тексели или установить GIF primitive.

**Главная проверяемая гипотеза — швы между плитками при upscale, а не отсутствие HD-пака.** Геометрия/UV, рассчитанные на родную сетку GS, при более частых raster samples открывают дробные зазоры или читают соседний/чёрный texel за границей плитки. Уменьшение HD-текстуры в GS VRAM здесь не является исправлением.

Подтверждение класса механизма в исходниках:

- `G/Renderers/HW/GSRendererHW.cpp:5523–5565`: отдельные upscale sprite fixes. `AlignSpriteX` прямо описывает чёрную вертикальную линию и расширяет последний X на `8/16` пикселя при половинной координате; `RoundSpriteOffset` исправляет UV отдельно.
- Там же `2662–2757`: nearest и linear требуют разных поправок; комментарий предупреждает, что изменение linear interpolation может затронуть alpha discard. Поэтому глобальное «прибавить полпикселя всему» не обосновано.
- Там же `6631–6685`: native/обычная half-pixel ветки используют разные vertex transforms; это не DDS decoding.
- `R/gpu/gs.wgsl:1364–1403`: собственный painter **уже** определяет coverage осевых краёв textured rectangular triangles по родной точке GS и не раскрывает субпиксельные щели.
- Там же `1441–1475`: sprite sample-centre correction, coverage по целому `x/y` и clamp выборки к первым/последним покрытым родным пикселям. Это готовая подходящая native альтернатива для сравнения, а не функция, которую надо написать заново.
- `R/../ipu/ipu.cpp:453–484`: CSC обрабатывает все пиксели каждого `16×16` macroblock; намеренного пустого крайнего столбца/строки здесь нет. Это **не** доказательство правильного MPEG/IPU decode конкретного ролика: такой дефект исключается только сравнением до/после GS.

**Не подтверждено:** какие именно native/game draw records породили показанные линии; исчезают ли они в painter при 1×/3×/6×; находятся ли линии уже в IPU/VRAM; есть ли отдельный горизонтальный дефект. Поэтому действующий shader не менялся по одному screenshot. Это source-grounded диагноз класса артефакта, не заявление о состоявшемся игровом исправлении.

Минимальное различающее сравнение у владельца GPU: один и тот же момент FMV, external/native painter, internal scale 1× и >1×, одинаковый crop/вывод, HD выключен только для этого сравнения. Линии только при >1× подтверждают upscale boundary; линии уже в родной VRAM/IPU направляют расследование в decoder/upload. Если native sprite-шов остаётся, нужен ограниченный `PS2_TRACE_DRAWS` захват: primitive, XYZ/XYOFFSET, UV/STQ, TEX0/TEX1, CLAMP, FRAME, alpha-test. Не переносить слепо все PCSX2 hacks.

## Как выбрать существующий собственный renderer

`R/external.cpp:68–76`: только `PS2_GS_BACKEND=pcsx2` включает DLL; пустое/отсутствующее значение её не выбирает. Значение `native` пока **недопустимо**. Это нужно согласовать с launcher, который может явно подставлять `pcsx2`.

`R/gs.cpp:548–578`: external branch вообще не создаёт native painter. Для собственного пути с `PS2_GPU` build: убрать `PS2_GS_BACKEND`, задать `PS2_GS=gpu` (primary, по умолчанию), `PS2_SCALE=1..6`. `PS2_GS=both` включает ещё CPU raster и не подходит для измерения production speed. При scale >1 GPU failure не должен молча превращаться в software 1×.

**Не начинать с `PS2_GPU_HW=1`.** `R/gpu/hwdraw.cpp:2–34` описывает экспериментальный card path: при scale !=1 всё отдаётся painter, при 1× непокрытые alpha/mask/format cases также возвращаются в painter. В исходнике приведены чужие игровые измерения, где он медленнее, и известный memory failure wide-routing. Это не более готовый путь к native HD, чем compute.

## Уже добавленный небольшой срез

### Подтверждённый startup-дефект: отключённые mipmaps всё равно компилировались

`gpu.cpp::make_mip` уже отключал все mip draws при `PS2_MIPMAP=0`, однако `init` безусловно запускал дорогую фоновую компиляцию mip shader, если WGSL объявляет `HAS_MIP`. Исправлен только этот случай: новый `mip_enabled` управляет созданием worker, browser synchronous build и счётчиком владельцев shader module. Иначе после пропуска worker оставалась бы лишняя module reference. **Default и включённые mipmaps не изменены.** Это не основание автоматически выключать mipmaps в игре; для полученного baseline с нулём mip draws это допустимый отдельный диагностический A/B.

Проверка: Clang `-std=c++20 -fsyntax-only -DPS2_GPU -ffp-contract=off` всего изменённого `gpu.cpp` с существующими wgpu headers — **PASS**. Source inspection сверила отключение с реальным `make_mip` consumer и обеими ветками desktop/browser. GPU запуск после изменения не выполнялся: владельцу сравнения проверить отсутствие строки `mipmap draw program compiled` при `PS2_MIPMAP=0`, сохранение plain pipelines/кадра и unchanged default. Это не обещание убрать все 31 с startup: plain shaders всё ещё компилируются.

### CPU byte stream для native HD lookup

Новый private header `R/gpu/replacement_stream.hpp`, без изменения production draw path:

- Получает **когерентное логическое VRAM-представление через callbacks существующего native GS**, а не содержит второй swizzler.
- `source_region(TEX0, CLAMP)` вычисляет текущие origin/extents по `SourceRegion::Create`; нулевая extent означает полную ось TEX0.
- `stream_indexed_level` формирует вход streaming XXH3 для пяти форматов всего наблюдаемого HD-пака: PSMT8/4/8H/4HL/4HH. Обычные PSMT8/4 идут по координатным рядам сырых 256-byte GS blocks; маленькие/masked/region варианты — по полезным строкам однобайтовых индексов. Сохранена асимметрия исходного предиката для Y-only region от нуля.
- `stream_palette` сериализует ровно 16/256 **уже развёрнутых активных** CLUT entries в little-endian, с неизменённой raw alpha. Выбор нужного historical CLUT slot и CPSM/CSA/CSM/TEXA-expansion — обязанность вызывающего owner.
- Подача отдельных уровней не reset-ит hash: применимые игровые mip levels добавляются в тот же state. Caller отвечает за level TBP/TBW и mip-adjusted region. Отсутствие mipmaps в DDS **не** доказывает отсутствие mip-уровней в игровом hash.
- Неподдержанные PSM, exponents >10, некорректные region/palette отклоняются до callbacks. Direct-colour FMV намеренно не включены в этот HD-срез.

Контракт сверялся с `G/Renderers/HW/GSTextureCache.cpp:9170–9217,9242–9301,9373–9404`. Hash-state следует брать из уже vendored `private/gs-source/.../3rdparty/include/xxhash.h`, не линковать GS DLL. Готовые digest/region передавать существующему `projects/ArTonelicoNative/src/pcsx2_replacement_key.hpp`; native `texture_id`/`palette_id` — invalidation identities, **не** эти digest.

### Выполненные CPU-проверки

Отдельный no-window harness включает **настоящий `R/gs.cpp`** для `build_tables`, `read_pixel`, block addresses; не копирует swizzle tables. Неиспользуемые game/runtime functions удаляются linker GC. Используется настоящий vendored XXH3. На синтетической 4 MiB VRAM, включая wrap в конце памяти:

- 25 level-stream fixtures: пять PSM × full/small/Y-origin-region/X-region/Y-only-zero-origin cases;
- 5 CLUT stream-vs-one-shot hash comparisons с сохранением alpha `0x80`;
- 4 current-CLAMP region cases, включая Y=80..128 и shifted region-repeat;
- 5 отказов без единого callback.

**PASS**, Linux Clang 18.1.3, C++20, `-Wall -Wextra -Werror`; отдельно **PASS** GCC 13.3.0 с AddressSanitizer + UndefinedBehaviorSanitizer. Clang sanitizer link недоступен из-за отсутствующих `libclang_rt.asan*` в существующем SDK; использован установленный GCC, ничего не устанавливалось.

Harness для передачи владельцу: `/home/xipong/.hermes/cache/scratch/native-renderer-route/probe.cpp` (обычный временный lifecycle scratch; перед длительным продолжением перенести полезный тест в project-owned tests). Оба запуска — через `scripts/agent-storage run`, бинарники удалены wrapper. Команда сборки внутри wrapper:

```bash
# ROOT=/home/xipong/agent-work-main/builds/ArTonelicoNative/private
# CXX=clang++; для sanitizer: CXX=g++, SAN='-fsanitize=address,undefined -fno-omit-frame-pointer'
"$CXX" -std=c++20 -O1 -g $SAN -ffunction-sections -fdata-sections \
  -Wl,--gc-sections -Wall -Wextra -Werror -Wno-unused-function \
  -I"$ROOT/runtime-desktop-v2/runtime/src/gs/gpu" \
  -I"$ROOT/runtime-desktop-v2/runtime/src/gs" \
  -I"$ROOT/runtime-desktop-v2/runtime/include" \
  -I"$ROOT/gs-source/third_party/src/pcsx2gs/pcsx2/3rdparty/include" \
  /home/xipong/.hermes/cache/scratch/native-renderer-route/probe.cpp \
  -o "$AGENT_OUT_DIR/probe" && "$AGENT_OUT_DIR/probe"
```

Это проверка byte-stream rules и XXH3 на native synthetic memory, **не** differential execution всего PCSX2 hash producer, не игровой key match и не GPU HD sampling. Header пока не вызывается из renderer; наличие кода не означает включённые HD-подмены.

## Точные следующие интеграционные швы

1. **Coherent CPU source, не readback на draw.** В `gpu.cpp` рядом с `append_upload`/`image_data` вести логическую CPU shadow для uploaded-only областей, используя те же GS formats/tables; local copy применять в том же порядке. В GPU primary `gs::memory()` не является актуальной VRAM. Переиспользовать block/page generation из decode cache (`989–1192`) и отказывать replacement для GPU-written/feedback источников. Захват в `plan_decodes` (`1311–1423`) должен видеть предшествующие upload/copy/CLUT commands, а не более позднее глобальное состояние.
2. **Palette history.** У каждого setup уже есть `word 22 = CLUT slot`, `words 16/17/20 = CPSM/CSA/TEXA`. Сохранять CPU-equivalent именно этого slot после native CLUT load; раскрывать выбранные 16/256 entries до `stream_palette`. `read_state` (`4064–4072`) возвращает только текущий slot и samples-scaled VRAM — это bounded diagnostic, не production hash API. Обновлённая палитра обязана менять lookup, даже при прежних индексах.
3. **Один настоящий JP match.** Посчитать XXH3, собрать существующим key adapter нормализованный key и сверить с индексом. По прежнему PCSX2 пути в первой JP-сцене уже сообщены 28 loaded matches; это evidence внешнего GS, не собственного hash producer. Старые `hd-textures.md`/spike до интеграции описывают более раннее состояние. Не считать key совпавшим лишь по адресу/TBP или serial папки.
4. **DDS вне 4 MiB.** Переиспользовать узкую DDS parsing/load ветку `private/gs-source/.../pcsx2-gs/compat/GSTextureReplacementLoaders.cpp`, contract уже проверенного `tools/index_hd_pack.py` и исходный BC3 payload; не тянуть GS cache/device abstraction. Практичный первый путь для painter: on-demand BC3 host textures и отдельные replacement bindings с split по binding, либо сжатый storage atlas + проверенный BC3 decoder. У текущего device нет запроса `TextureCompressionBC` (`gpu.cpp:3246–3252`); первый вариант требует feature check и обновления pipeline layout. Второй не требует BC feature, но decoder ещё не реализован — готового BC3 WGSL decoder здесь не обнаружено.
5. **Sampling до округления.** `gs.wgsl:835–871` — точка ветвления **до** native floor/half-texel. Нужны metadata отдельно от `setup word 24`: replacement offset/id, dimensions/stride, source extent/origin, levels. `hd_xy=(gs_xy-origin)*hd_size/source_size`; `-0.5` для manual bilinear уже на HD-сетке. Не делать `floor(gs_xy)*4`, не пропускать готовый DDS RGBA через CLUT. Сохранить TFX/TCC, tests, fog, raw alpha/blend/write masks и PS2 clamp/repeat для каждого tap. При 4× pack output должен реально использовать разные HD texels внутри одного PS2 texel; native sprite snapping/clamp не должен уничтожать эти дробные координаты.
6. **LRU и fallback.** Отдельный bounded replacement cache, native miss без ошибки. Palette/content/region смена и GPU render-to-texture инвалидируют запись или запрещают её; retirement upload/bindings должен учитывать in-flight batch. Считать lookup hit, DDS load, replacement draw отдельно: «4807 файлов найдены» не доказывает ни одного из них. Первый GPU acceptance — один key и одна различимая HD-деталь, затем расширение покрытия и output 1080p/QHD/4K.

Это bounded дальнейший vertical slice, а не новый общий renderer framework. Изменения host/window/CMake/defaults для этой работы не вносились. Новую replacement binding/table и согласованный потребитель нужно довести вместе, а не объявлять HD по одному hash helper.

## Цена из текущих исходников и проверка скорости

Из `native_video.hpp:64–74` и `gpu.cpp:3388–3408`: логические allocations VRAM=`4*s² MiB`, scratch=`8*s² MiB`, readback=`4*s² MiB`.

| Internal scale | VRAM | scratch | readback | Сумма трёх buffers |
|---:|---:|---:|---:|---:|
| 1× | 4 MiB | 8 MiB | 4 MiB | 16 MiB |
| 2× | 16 MiB | 32 MiB | 16 MiB | 64 MiB |
| 3× | 36 MiB | 72 MiB | 36 MiB | 144 MiB |
| 4× | 64 MiB | 128 MiB | 64 MiB | 256 MiB |
| 6× | 144 MiB | 288 MiB | 144 MiB | 576 MiB |

Это byte budget из source, не измерение dedicated VRAM/драйверного overhead. Дополнительно уже существуют decoded buffer **48 MiB = 32 MiB persistent + 16 MiB transient**, upload cache 16 MiB (+ CPU mirror), CLUT storage 4 MiB, command arenas/параметры/буферы вывода. Самый крупный storage binding при 6× — scratch 288 MiB, выше базового WebGPU 128 MiB; реальные granted limits проверяются runtime. Supersampling увеличивает raster work и основные buffers квадратично, не является бесплатным HD.

`sample_scaled` (`gs.wgsl:713–732`) для специальных nearly-1:1 render-target copies выполняет `(2*s-1)²` inner bilinear reads. Это дополнительный условный фактор сверх количества samples, а не доказанная цена FMV: сначала установить, что реальные draws входят именно в эту ветку.

Полный RGBA decode всего пака — 17 516 855 296 bytes (~16.31 GiB) до overhead, поэтому preload исключён. Типичный 1024² DDS: BC3 1 MiB, RGBA8 4 MiB. Имеющиеся 48 MiB decoded не рассчитаны на все HD assets; нужен on-demand отдельный cache.

`gpu::download` (`4051–4061`) вызывает flush/submit/map barrier; `read_state` читает всю scaled VRAM и текущую CLUT. Хеширование через них каждого draw добавит sync stalls и способно сделать медленные меню ещё медленнее. Начать с bounded capture можно, shipping lookup — только cached CPU shadow/identity.

Для родителя: существующие `PS2_GPU_WGPU_TIME=300`, `PS2_READBACK_LOG`, `PS2_DECODE_CACHE_STAT=1`, `PS2_HITCH_LOG` позволяют разделить own CPU work, wgpu waits, readback и misses. Учитывать, что `PS2_PRESENT_LOG` отключает submit thread (`gpu.cpp:453–465`), а compile/start-up/warm-up не равны steady-state menu time. Сравнивать одну сцену/состояние, без tracing overhead в финальном замере. До этих измерений обещать ускорение меню/загрузок от смены GS нельзя.

## Полученный настоящий baseline: не путать startup со steady state

Родитель выполнил оба actual runs; просмотрены их `probe-receipt.json` и native `native.log` в ZIP:

- Own WGPU 4×: **2400 frames, exit 0, misses=[], 51.621 с**, headless, 9 PPM captures, кадры 2560×1792. Evidence: `/home/xipong/agent-work-main/logs/agent-runs/at-native-logo-base-b587d29c9c6343e3a2afb4d549830607/kept/out/`.
- PCSX2 GS 4×: **2400 frames, exit 0, misses=[], 8.974 с**, private window, closing snapshot, тот же EXE hash и 11 803 368 624 EE cycles. Evidence: `.../at-gs-logo-base-44c7217cb41d4fd5877af677f1c6064b/kept/out/`.
- В native log **девять plain shaders compiled in 31293 ms**, до открытия disc; отдельно фоновый **mipmap draw program compiled in 43514 ms**, при этом **0 mip setups/shapes**. Вычитание первого startup-интервала оставляет 20.328 с на прочую работу, но это **не steady-state FPS**: остаются captures, warm-up, concurrent compilation и различная threading/presentation mode. Из отношения полных elapsed нельзя заключать, что сам native rasterizer медленнее в таком отношении или работает ниже 60 fps.
- Native summary: **23973 submits**, upload 23977, load_clut 2282, display 9, raster 4560, snapshot 1140, decode 0. Это примерно 9.99 submits на field; нужно измерить submit boundaries/`wgpu-time`, а не предполагать, что виноваты decoded cache либо sampler. Background mip compilation не нужна этому baseline; новый opt-out repair позволяет удалить её из отдельного измерения без изменения этих draws.
- Нажатие Start только с frame 1800 оставило оба run на memory-card notice; **FMV этим baseline ещё не проверен**. У родителя выполняется следующий FMV case и добавляется closing native PPM для сравнения одинаковых window/threaded режимов. На supplied реальном пользовательском логе сообщены paced 60.06 fps/4199 frames/69.91 с и WASAPI 0 dropped; эти сведения не превращаются в вывод о native performance или GPU crash.

**Новый default на native 4× пока не принимать.** Следующее необходимое измерение — сопоставимые window/threaded runs с одинаковым capture policy и отдельным startup/steady interval.

## Что осталось у владельца настоящего GPU

- Проверить painter FMV/меню/первую сцену/бой при нескольких scale, отдельно читать временные границы EE/IOP/IPU/GS. Данный документ не подменяет этот результат.
- По visual evidence исправлять только воспроизведённый missing seam; готовые native coverage fixes уже существуют.
- Довести coherent hash → один реальный pack hit → external BC3 data → настоящий HD draw. Пока это отсутствует, переключение default на native потеряет текущую external-GS HD-функцию.
- После native quality/HD acceptance явно выбрать default в launcher/export pipeline, оставить PCSX2 как пользовательский fallback; не изменять замороженный старый runtime/GS.
