# Повторное использование подготовленной работы рендера

Изменение относительно `ac5eaaa8` переносит повторную подготовку к владельцам
неизменяемых значений с точными входами и событиями отзыва. Сохранённые
результаты продолжают принадлежать записанным и отправленным draw.

## Устранённая работа и её владелец

| Граница | Повторная работа | Канонический владелец |
|---|---|---|
| Материал Screen/World/HUD | Полная упаковка raster/mip operands при каждом draw | [`material_program::Compiler`](../../../upstream/runtime/runtime/src/render/gpu/source_material_program.hpp) |
| Выбор image/palette/mips | Повторное разрешение всех источников после любой публикации в реестре | [`Registry::observe`, `SourceReceipt` и `TextureViews`](../../../upstream/runtime/runtime/src/render/gpu/native_image_views.hpp) |
| Текстурные данные | Разворачивание RGBA и пространственный анализ до первого реального потребителя; повторный анализ индексов при перекраске | [`texture_program::Pixels`](../../../upstream/runtime/runtime/src/render/gpu/native_texture_program.hpp), [`AtlasOpacity`](../../../upstream/runtime/runtime/src/render/gpu/native_texture_opacity.hpp), `TextureDecoder` |
| HD и локализованное artwork | Получение нового shared owner неизменённого каталога на каждом материале; lookup заведомо неподходящей формы | [`PublishedLease::Observer`](../../../upstream/runtime/runtime/include/at1_published_lease.hpp), `at1::hd::Consumer` |
| Боевые подписи | Получение publication lease и линейный поиск атласа при каждом обращении | [`battle_materials::SourceBindings`](../../../native/at1_battle_materials.hpp) с тремя выбранными атласами |
| Видимость комнаты | Построение маски при неизменных численных границах камеры | [`RoomVisibility::sample`](../../../upstream/runtime/runtime/include/at1_room_visibility.hpp) конкретного неизменяемого room roster |
| Объявления Vulkan | Создание одинаковых живых shader/layout объектов; подготовленный допуск новых descriptor sets | [`LiveDeclarations`](../../../upstream/runtime/engine/vulkan/src/pipeline/declarations.rs), [`BindingPlan`](../../../upstream/runtime/engine/vulkan/src/pipeline/bindings.rs) |
| Запись Vulkan | Повторные bind и dynamic-state команды после окончания логической rendering scope | [`CommandState`](../../../upstream/runtime/engine/vulkan/src/commands/state.rs) конкретного command buffer |
| Чтение установленного RPK | Разбор имени и повторный обход каждого закреплённого родителя при открытии члена | [`installed_file::Source`](../../../native/at1_installed_file_source.hpp) и Windows opener закреплённого корня |

## Точные зависимости и отзыв

### Материал

`Input::capture` сохраняет только читаемые raster/mip-компилятором значения:
формат, размеры, фильтрацию, wrap, scissor, blend/test, маски цвета и глубины,
TEXA, DIMX, fog и policy. Адреса размещения, identity поверхности и XY offset
остаются у своих владельцев. Хеш выбирает набор; попадание требует полного
равенства входов. Изменение только FIX/TEXA обновляет соответствующие operands.
Draw получает значения программы, поэтому вытеснение её записи не меняет draw.

### Исходные изображения

`Registry::observe` выдаёт Image lease и слабый `SourceReceipt`. Единственный
сильный владелец токена находится в текущей записи реестра. Замена samples,
release, clear и restore отзывают токен; старый Image остаётся читаемым.
Байт-в-байт одинаковая публикация сохраняет токен. Незавершённый или отменённый
upload не отзывает ещё действующую публикацию.

`TextureViews` проверяет только выбранную палитру и выбранные mip-уровни:
максимум восемь зависимостей. Удерживаемая старая сцена и история одинаковых
пикселей не могут сделать отозванный источник текущим. Повторный mount/restore
создаёт новые идентичности. Слабый индекс views не удерживает Texture.

### Пиксели, палитра и GPU

Программа пикселей связана с ownership исходного `ImagePixels`, форматом,
исходным stride и crop. Она сохраняет использованные индексы либо точные
сведения о direct-color samples. Смена CLUT/TEXA применяет новый `Mapping`
к этим сведениям. RGBA разворачивается при запросе `image()` сразу в конечный
physical mip; подходящие CT32 rows заимствуются из неизменяемого владельца.

Tile bounds и bilinear support строятся по запросу пространственного
потребителя. Для indexed image support зависит от набора индексов с ненулевой
альфой: перекраска RGB при том же наборе сохраняет плоскость покрытия.
Неполная палитра, другой crop или другие pixels требуют нового доказательства.

Преобразованные palette programs теперь разделяются разными image/crop.
Ключ проверяет канонического владельца цветов, bank и эффективные CT16
TEXA/AEM operands. Raw palettes не получают новых программ из-за неиспользуемых
TEXA. Удерживаются канонические цвета, а не логическая публикация CLUT.

Подготовленный, но ещё не sampled `DecodedTexture` имеет отдельный CPU owner.
Лимит 8 MiB учитывает source capacity, palette и максимальные будущие
tile/support/chart данные. Допуск требует повторного использования всех
source/palette programs либо ещё живого полного результата. Поток первых
обращений остаётся слабым и не вытесняет полезные CPU recipes.
Перед expansion или GPU allocation CPU-удержание снимается. Начавший sampling
объект не возвращается в CPU cache, в том числе после отказа upload; внешний
владелец может повторить upload без новой expansion. Retirement source/mips/CLUT
проверяется существующим ограниченным обходом. Replacement recipes сохраняют
прежнее владение: их наблюдаемый borrowed payload пока не отделён от результата.

Cache hold и lease сцены учитываются раздельно. Вытеснение снимает cache hold;
последний читатель определяет освобождение. Переиспользование GPU storage
требует полного retirement, включая descriptor, pending и submitted owners.
Device reset очищает привязки и программы соответствующего decoder.

### Каталог HD и установленный файл

`refresh_sources()` вызывается до `may_replace()`. Неизменённый каталог
распознаётся по публикации без нового read pin и shared-owner acquisition.
Смена каталога очищает source matches и выбранные overrides; смена pack
перестраивает допуск по форме. Полная проверка content и неоднозначности
остаётся после фильтра. Явный `bind_sources(nullptr)` освобождает и Observer.

Observer имеет одного вызывающего владельца; move сбрасывает metadata источника.
Значение может пережить publisher; перед наблюдением нового publisher в памяти
прежнего требуется `reset()`. Рабочий `source_catalog` имеет статическое время жизни.

Боевые подписи используют такой же допуск публикации. Один проход каталога
выбирает три оригинальных atlas с прежним правилом первого совпадения.
Смена каталога перестраивает выбор, отсутствие atlas даёт пустой результат,
а отзыв `battle_resource_served` освобождает текущую таблицу. Старые подписи
сохраняют свой asset lease; допуск widget, UV и TEX0 остаётся живой проверкой.

### Видимость комнаты

`RoomVisibility` удерживает две последние неизменяемые маски. Ключ состоит
ровно из численных плоскостей `RoomAperture`, читаемых классификатором:
матрицы, viewport, widescreen scale и logical origin учитываются через эти
плоскости. Номер публикации камеры и частота вывода не меняют геометрию.
Одинаковые запросы authored и interpolated камеры могут чередоваться без
повторного обхода дерева. Новая геометрия принадлежит другому room owner.

Perspective, некорректная камера и неподходящий billboard по-прежнему
отклоняются до поиска маски и сохраняют консервативный полный набор draw.
Mutex защищает допуск и индекс при одновременных запросах. Нехватка памяти
не публикует незавершённую маску; старые leases переживают вытеснение и room.

### Установленный RPK

RPK source сохраняет допуск, каталог и подготовленный opener. Каждый запрос
владеет своим leaf handle. Проверки identity, изменения файла и текущего пути
сохраняются, включая запись через Linux/WSL. После положительного допуска fixed local NTFS
root-relative open устраняет обход `D` родителей на каждую live-проверку.
UNC/WSL, mapped remote drives и неизвестные/другие тома сохраняют абсолютный
обход, чтобы внешняя замена корня не скрывалась за прежним handle.
Неподдержанный native API также возвращает прежний безопасный обход.
Полный контракт и счётчики: [нативное файловое чтение](../../runtime/native-file-io.md).

### Объявления и команды Vulkan

Device индексирует живые shader/layout объявления слабыми ссылками. Одинаковые
параллельные запросы разделяют один результат; независимое native creation
выполняется вне mutex индекса. Отказ удаляет незавершённую запись и будит ожидающих.

Владелец сцены удерживает и повторно использует готовые descriptor sets. Новый
запрос проходит подготовленные правила layout и заполняет native update template;
результат удерживает все свои ресурсы до последнего потребителя. Второго индекса
всех живых комбинаций ресурсов в Vulkan нет: подготовка новой сцены не обходит
bindings ранее опубликованных кадров. Пул layout выдаёт только свободные native
sets; новый запрос не перезаписывает set, который ещё читает GPU.

`CommandState` живёт ровно до reset command buffer. Graphics и compute имеют
раздельные bindings. Layout compatibility, dynamic offsets и disturbance
нижних/верхних descriptor sets определяют необходимые повторные bind.
Статический pipeline отзывает применённые dynamic material values.
Завершение rendering scope само по себе не сбрасывает применённое состояние.

### Публикации World

Части одного неизменяемого model owner разделяют численные параметры программы
и их позднюю GPU-публикацию. Точное сравнение учитывает читаемую камерой матрицу,
позицию глаза для gloss и наблюдаемую normal basis. Динамический UV остаётся
у своего владельца и не попадает в этот source cache.

`WorldState` хранит пул до восьми свободных `WorldInstance`. Последний читатель
сцены возвращает объект в пул; новая публикация забирает свободный объект без
обхода очереди живых сцен. Возврат с другого потока защищён короткой блокировкой,
а уничтожение выполняется вне неё. Поколение выбранного resource запрещает
возврат отозванного старого источника после замены; отзыв чужого resource
не сбрасывает подготовку этого instance. Удаление состояния освобождает пул,
но удержанная старая сцена продолжает владеть своей публикацией.

Для подготовленных вершин 1 024 наблюдения делят общую ограниченную FIFO.
Хеш индексирует наблюдения, но переполнение отдельной корзины не вытесняет
повторяющийся mesh при свободных слотах в других корзинах. Только повтор
в другом recording допускает CPU-подготовку; точный ключ и общий лимит
32 MiB на CPU-рецепты и GPU-страницы сохраняются. Проверки и замеры:
[исправления регрессий #372](../../testing/pr372-regression-validation.md).

## Ограничения удержания

| Структура | Ограничение и освобождение |
|---|---|
| Material compiler | 128 наборов по 2 записи; последний материал имеет прямой быстрый путь |
| Texture selections | 32 набора по 4 записи, всего 128; зависимости и Texture слабые |
| Pixel history Registry | До 16 MiB и 1024 записей; точное сравнение после хеша |
| Pixel programs | 32 MiB cache hold; charge заранее включает возможные tile sets; большие живые leases допустимы отдельно |
| Palette programs | 256 KiB на данные и фиксированный индекс; общий canonical palette консервативно начисляется каждому bank |
| CPU texture recipes | 8 MiB отдельного charge, включая разделяемые source capacities и возможные lazy metadata; это не измерение RSS |
| Decoded GPU textures | Cache hold 96 MiB, либо 256 MiB для discrete adapter; live leases могут пережить вытеснение |
| HD selections и memo | 64 выбранных override; по 2048 записей в native memo и pixel-digest memo |
| Боевые atlas | Три alias lease на текущий каталог; отзыв допуска освобождает таблицу |
| Видимость комнаты | Две маски по числу placements, плюс фиксированные ключи; старые recording leases учитываются отдельно |
| Vulkan declarations | Слабые записи; очистка мёртвых после 64 успешных созданий, живые владельцы определяют количество ресурсов |
| Публикации World | До восьми свободных instances на состояние; живые сцены независимо удерживают все свои публикации |

В слабых индексах Texture/palette и support удаляются истёкшие записи.
Бюджет cache hold не ограничивает память всех одновременно живых сцен.

## Сохраняемые действия

Draw, dispatch, resource dependency, переходы image layout и barriers проходят
прежние границы. Совпадение target не делает два прохода взаимозаменяемыми.
Alpha, TEXA/AEM, palette coverage, scissor, mip, depth/blend и color masks
сохраняют свой контракт. Source time, порядок событий, Present и доказательства
повторного показа изображения не изменены этим механизмом сохранения работы.

## Счётчики работы

| Граница | Счётчики и смысл |
|---|---|
| Material compiler | `compiled`, `reused`, `operand_groups`: допуски и реально обновлённые группы operands |
| TextureViews | `requests`, `reused`, `resolved`, `source_reads`, `palette_builds` |
| TextureDecoder | `scanned_texels`, `expanded_texels`, `programs`, `program_hits`, `support_texels`, `support_planes`, `support_hits`, `retained_program_bytes`; palette entries/programs/hits/bytes; recipes/hits/bytes/evictions/retirements |
| HD | `[native-hd] source_observations`, `source_acquisitions`, `source_shape_filtered`, `pixel_digest_scans` |
| Battle sources | `SourceBindings::Work`: `requests`, `publications`, `catalog_scans`, `asset_checks`, `reused` |
| Room visibility | `sample_work()`: `requests`, `reused`, `materialized`; попадание не строит массив и не обходит дерево |
| Vulkan recorder | `at1VkEncoderGetWorkCounts`: state requests/commands, material requests/commands, descriptor sets и native bind calls |
| Vulkan descriptor | `at1VkDescriptorSetLayoutGetWorkCounts`: `requests`, `materializations`, `failures`, `nativeUpdates`; `reused` оставлен для ABI и равен нулю, повторное использование handle происходит у владельца |
| RPK open | `[rpk-open] relative_attempts`, `relative_opened`, `unsupported`, `rejected` показывают фактически выбранный маршрут |

Encoder work читается единственным host owner до `Finish`, без ожидания GPU.
Счётчики операций подготовки и записи не измеряют GPU-time, физический показ или FPS.

## Измерение CPU-компилятора материала

В [CSV](material-program-benchmark.csv) сохранены все 24 измерения: четыре
сценария, DIMX выключен/включён, три раунда. Компилятор GCC 14.2.0
(`Debian 14.2.0-19`), `-std=c++20 -O2 -Wall -Wextra -Werror -pthread`.
Каждый раунд содержит 1 048 576 запросов; измеряется process CPU time через
`std::clock()`, порядок baseline/candidate чередуется. Baseline использует
[замороженные make_setup/make_mip из ac5eaaa8](../../../tests/rendering/materials/source_material_program_oracle.hpp).
В таблице медианы трёх раундов, изменение вычислено из этих двух медиан.

| Сценарий | DIMX | Baseline, ms | Retained, ms | Изменение CPU time |
|---|---:|---:|---:|---:|
| repeated | 0 | 35.664 | 14.698 | −58.8% |
| source-rebinding | 0 | 33.550 | 15.241 | −54.6% |
| material-cycle | 0 | 34.962 | 21.735 | −37.8% |
| cold-stream | 0 | 33.358 | 35.021 | **+5.0%** |
| repeated | 1 | 62.743 | 14.543 | −76.8% |
| source-rebinding | 1 | 67.311 | 14.825 | −78.0% |
| material-cycle | 1 | 64.397 | 21.001 | −67.4% |
| cold-stream | 1 | 55.896 | 34.597 | −38.1% |

`repeated` и `source-rebinding` компилируют один вариант, `material-cycle`
содержит 32 варианта. `cold-stream` циклически обходит 4096 вариантов:
все 1 048 576 запросов требуют компиляции, попаданий нет. Его регрессия без
DIMX показывает цену удержания и поиска при отсутствии повторов. С DIMX
дифференциальное обновление сохраняет уже упакованную матрицу.
Три раунда показывают заметный разброс. Микрозамер не измеряет всю игру,
переход в бой или FPS RX 6800 XT.

## Измерение подготовки видимости

В [CSV](room-visibility-benchmark.csv) сохранены все 18 измерений для
[CPU-стенда](../../../tests/rendering/geometry/room_visibility_benchmark.cpp):
4096 placements, 16 384 запросов, три раунда с чередующимся порядком.
Использованы GCC 14.2.0, `-std=c++20 -O2 -Wall -Wextra -Werror -pthread`,
process CPU time. Построение общего spatial index прогревается до замера.
Baseline компилируется с заголовком `at1_room_visibility.hpp` из `c3913495`;
кандидат использует текущий заголовок и `-DRETAINED`. Остальной код стенда
и входные данные одинаковы, контрольные суммы совпали во всех парах.

| Камера | Baseline, ms | Retained, ms | Построено масок кандидатом, включая прогрев |
|---|---:|---:|---:|
| Неизменные плоскости, новые publication IDs | 100.614 | 0.848 | 1 |
| Чередование двух apertures | 105.520 | 0.940 | 2 |
| Постоянно новый pan, 4096 вариантов | 101.698 | 92.962 | 16 384 |

Здесь измерена только подготовка видимости. В третьем сценарии обход дерева
сохраняется на каждом новом запросе, а shared owner и поиск добавляют работу.
Его разброс составил 94.011–133.002 ms у baseline и 91.298–106.895 ms у
кандидата; эти данные не подтверждают ускорение самого холодного обхода.
Проверка lifecycle отдельно включает 8193 обращения с одной компиляцией,
смену viewport/origin/scale, нехватку памяти, вытеснение и concurrent readers.
Сквозной `test_persistent_qmap_sources` также прошёл на исходном retail AOT
под ASan/UBSan: пять форматов, callbacks/checkpoints, 20 capture policies,
40 display aliases, повторная камера, изменённая геометрия и lifetime.

Для боевых подписей fixture выполняет 86 016 повторных обращений через
production entry point и сравнивает каждый результат с прежним поиском.
Baseline выполняет 1 892 352 проверок asset; после допуска новой таблицы
повторные обращения выполняют ноль проверок asset и ноль проходов каталога.

## Измерение CPU-подготовки текстур

[Стенд](../../../tests/rendering/textures/native_texture_prepare_bench.cpp)
скомпилирован одним и тем же исходником против `c3913495` и CPU recipe owner
из этого PR. Измеренные production headers и benchmark source побайтово
совпадают с интегрированными в ветку.
[CSV](texture-preparation-benchmark.csv) содержит все 24 строки: четыре
сценария, три раунда, чередование baseline/candidate. Компилятор GCC 14.2.0,
флаги `-std=c++20 -O2 -Wall -Wextra -Werror -pthread -ffunction-sections
-fdata-sections -Wl,--gc-sections`. Измеряется process CPU time; создание входов
и финальный teardown исключены. SDK нужен только для API symbols, Vulkan
device не создаётся и GPU-работы нет.

В каждом прогоне 64 неизменяемых indexed images 16×16, CT16-палитры из
настоящего `Registry::intern_palette`, TEXA `0x8010` и 262 144 `prepare()`.

| Сценарий | Baseline, медиана ms | Retained, медиана ms |
|---|---:|---:|
| Предыдущий кадр освобождён до следующей подготовки | 389.527 | 16.799 |
| Цикл 32 палитр | 414.709 | 330.373 |
| Холодный поток 4096 палитр | 466.428 | 472.357 |
| Предыдущие draw ещё живы | 17.367 | 15.716 |

Для повторяющихся кадров число allocations уменьшилось с 1 048 705 до 514,
суммарный объём выделений с 635 458 696 до 200 912 bytes. Построено 64 source
programs и 128 recipes; последующие 262 016 обращений используют CPU owner.
Палитра преобразована один раз, 256 entries. Это устранение повторного
создания после frame handoff; сами source texels уже сканировались один раз
и в baseline данного дополнительного сравнения.

32-палитровый набор превышает консервативный бюджет recipes, поэтому там
сохраняется их пересборка; выигрыш даёт общий palette program. У холодного
потока allocations не изменились, recipe retention и evictions равны нулю.
Объём выделений увеличился на 2.64% из-за metadata. Его время колебалось
392–756 ms у baseline и 433–484 ms у кандидата; устойчивого холодного ускорения
нет, а разница медиан не является точной оценкой overhead. Эти компонентные
CPU-замеры не определяют FPS игры или длительность входа в бой.

## Уведомления об изменениях игровой памяти

Два native writer обходили общий механизм отзыва source proofs. Text layout
теперь публикует только изменённые width/height/summary spans после полного
budget preflight; Save/Load artwork публикует изменённые RGB bytes после
прежних stock guards, сохраняя alpha и deferred ownership. Refusal и no-op
не отзывают результаты. Проверка text reducer против оригинального AOT прошла
на 884 случаях, 264 native reductions и 5657 checks под ASan/UBSan.

Save fixture проверяет canonical writer, точные пересечения source subscriptions,
отказ `draw_source` и deferred isolation. Успешный полный `draw_source` с
аутентифицированным stock background локально не запускался: вход не предоставлен.
Опциональный `AT1_SAVE_BG_RGB` использует неизменённые production hashes.

## Воспроизводимые проверки

Настройте SDK и инструменты по [SOURCE-BUILD](../../../SOURCE-BUILD.md).
Из корня checkout исполняются проверки семантики и времени жизни:

```sh
AT1_UI_SANITIZE=1 AT1_HD_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  python3 -m pytest -q \
  tests/runtime/test_published_lease.py \
  tests/rendering/materials/test_source_material_program.py \
  tests/rendering/textures/test_native_image_resources.py \
  tests/rendering/textures/test_native_image_views.py \
  tests/rendering/textures/test_native_texture_program.py \
  tests/rendering/textures/test_texture_overrides.py \
  tests/test_native_hud_gpu.py tests/resources/test_archive_residency.py \
  tests/resources/test_installed_rpk_mount.py
```

Режим `benchmark` печатает все JSON-строки раундов. Отдельные итоговые строки
содержат минимумы; таблица выше использует медианы. Соберите без sanitizers:

```sh
g++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread \
  -Iupstream/runtime/runtime/include -Iupstream/runtime/runtime/src \
  -Iupstream/runtime/runtime/src/render/gpu -Inative \
  tests/rendering/materials/source_material_program_cpu.cpp \
  -o "$AGENT_OUT_DIR/material-program"
"$AGENT_OUT_DIR/material-program" benchmark
```

Vulkan fixtures требуют доступного ICD. Для программного воспроизведения
задайте `VK_DRIVER_FILES` на установленный lavapipe ICD и сохраните его версию.

```sh
export AT1_LINUX_VULKAN_ROOT="$AGENT_OUT_DIR/retained-sdk"
python3 tools/build_vulkan.py --sdk "$AT1_LINUX_VULKAN_ROOT" \
  --target-dir "$AGENT_OUT_DIR/retained-vulkan" --jobs 4
cargo test --manifest-path upstream/runtime/engine/vulkan/Cargo.toml \
  --locked --offline --features shader-fixtures \
  --target-dir "$AGENT_OUT_DIR/retained-vulkan" --lib -- \
  --skip wsi::tests --skip commands::queue::tests \
  --skip commands::packet::tests::detailed --include-ignored --nocapture
AT1_UI_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 CXX=g++ python3 -m pytest -q \
  tests/rendering/textures/test_native_texture_cache.py \
  tests/rendering/presentation/test_present_capture.py
```

## Зафиксированная проверка и оставшиеся границы

| Набор | Результат при подготовке изменения |
|---|---|
| Vulkan declarations/bindings/state | 17 тестов прошли; выборка включает baseline Vulkan 1.3, inline 1.4, переходы и worker replay |
| Объединённые GPU texture/present fixtures | 15 тестов прошли на собранном backend, ASan/UBSan с `detect_leaks=0` |
| Дополнительный palette/CPU recipe owner | Финальные 17 Vulkan cache cases и 5 CPU program cases прошли с ASan/UBSan; promotion, отказ/retry, retirement и budget pressure включены |
| Room + authored writers | Room lifetime/retry/concurrency, исходный Qmap AOT, text reducer AOT и save RGB writer прошли; stock draw_source success требует частного входа |
| Material + HUD, итоговый прогон | 4 теста прошли |
| Начальный core-прогон | 7 прошли, 5 завершились ошибкой LeakSanitizer под ptrace; те же 5 binaries прошли с `detect_leaks=0` |
| Пакет ресурсов | `native slice archive transform receipt mismatch: audio` воспроизведён и на неизменённом `ac5eaaa8`; это существующий отказ package gate |
| Windows на `c3913495` | Production source compile и реальное исполнение relative-source fixture прошли в [CI](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/runs/48691376463/job/149667346301) |
| Runtime CI на `c3913495` | Все семь выполняемых jobs прошли, включая source-only acceptance и финальные World/HiP/Field pixels; шесть full-scope jobs пропущены настроенным smoke scope |

Начальный локальный sanitizer gate имеет описанное ограничение ptrace:
повтор с отключённым leak detector проверяет ASan/UBSan, но не утечки LSan.
Полный source-only gate на `c3913495` прошёл в обычном CI-окружении.
Прохождение CPU/pixel fixtures не заменяет PLAYER-прогон на целевом драйвере.
Для оценки перехода в бой сохраните одинаковые ввод, разрешение, язык,
art/audio и состояние pipeline cache, затем отдельно сравните допуск ресурсов,
подготовку текстур, запись команд, GPU execution и первую показанную картинку.
Захват и трассировку выполняйте отдельным прогоном.
