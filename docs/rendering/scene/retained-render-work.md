# Повторное использование подготовленной работы рендера

Повторная подготовка принадлежит владельцам неизменяемых значений с точными входами и событиями отзыва. Сохранённые результаты продолжают принадлежать записанным и отправленным draw. Размеры кэшей и способы удержания — изменяемые решения, а не требования проекта.

## Устранённая работа и её владелец

| Граница | Повторная работа | Канонический владелец |
|---|---|---|
| Материал Screen/World/HUD | Полная упаковка raster/mip operands при каждом draw | [`material_program::Compiler`](../../../upstream/runtime/core/runtime/include/ps2/source_material_program.hpp) |
| Выбор image/palette/mips | Повторное разрешение всех источников после любой публикации в реестре | [`Registry::observe`, `SourceReceipt` и `TextureViews`](../../../upstream/runtime/core/runtime/src/render/gpu/native_image_views.hpp) |
| Текстурные данные | Разворачивание RGBA и пространственный анализ до первого реального потребителя; повторный анализ индексов при перекраске | [`texture_program::Pixels`](../../../upstream/runtime/core/runtime/src/render/gpu/native_texture_program.hpp), [`AtlasOpacity`](../../../upstream/runtime/core/runtime/src/render/gpu/native_texture_opacity.hpp), `TextureDecoder` |
| HD и локализованное artwork | Получение нового shared owner неизменённого каталога на каждом материале; lookup заведомо неподходящей формы | [`PublishedLease::Observer`](../../../upstream/runtime/core/runtime/include/ps2/published_lease.hpp), `at1::hd::Consumer` |
| Боевые подписи | Получение publication lease и линейный поиск атласа при каждом обращении | [`battle_materials::SourceBindings`](../../../native/at1_battle_materials.hpp) с тремя выбранными атласами |
| Видимость комнаты | Построение маски при неизменных численных границах камеры | [`RoomVisibility::sample`](../../../upstream/runtime/runtime/include/at1_room_visibility.hpp) конкретного неизменяемого room roster |
| Объявления Vulkan | Создание одинаковых живых shader/layout объектов; подготовленный допуск новых descriptor sets | [`LiveDeclarations`](../../../upstream/runtime/core/engine/vulkan/src/pipeline/declarations.rs), [`BindingPlan`](../../../upstream/runtime/core/engine/vulkan/src/pipeline/bindings.rs) |
| Запись Vulkan | Повторные bind и dynamic-state команды после окончания логической rendering scope | [`CommandState`](../../../upstream/runtime/core/engine/vulkan/src/commands/state.rs) конкретного command buffer |
| Чтение установленного RPK | Разбор имени и повторный обход каждого закреплённого родителя при открытии члена | [`installed_file::Source`](../../../upstream/runtime/core/runtime/include/ps2/installed_file_source.hpp) и Windows opener закреплённого корня |

## Точные зависимости и отзыв

### Материал

Screen, World и HUD используют одинаковые 25 слов растеризации и одно
слово фильтрации. Старший используемый mip-уровень вычисляется вместе с
материалом. Дополнительные поля шейдера заполняются при записи примитива.
Ключ учитывает читаемые биты формата, размеров, фильтрации, адресации,
scissor, blend/test, масок цвета и глубины, AEM, тумана и режима рисования.
Адреса размещения, XY offset и DIMX на материал не влияют. FIX и две
альфы TEXA записываются при выборе программы. Они не занимают отдельные
записи кэша. Команда получает копию итоговых значений.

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

Для подготовленных вершин общая очередь FIFO хранит до 2 048 наблюдений.
Хеш индексирует наблюдения, но переполнение отдельной корзины не вытесняет
повторяющийся mesh при свободных слотах в других корзинах. Только повтор
в другом recording допускает CPU-подготовку; точный ключ и общий лимит
32 MiB на CPU-рецепты и GPU-страницы сохраняются. Проверки и замеры:
[исправления регрессий #372](../../testing/pr372-regression-validation.md).

## Ограничения удержания

| Структура | Ограничение и освобождение |
|---|---|
| Material compiler | 128 записей с проверкой полного ключа и прямым доступом к последней |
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

## Измерения и уведомления об изменениях памяти

Проверяйте повторную подготовку по счётчикам владельца на одном входе, включая изменившийся ресурс и живого старого читателя. Измеряйте стоимость попадания, отзыва, промаха и фактического исполнения. Для source writers проверяйте, что настоящие изменения уведомляют затронутые подписки; отказ и no-op не отзывают результат.

[Исторические замеры, контрольные нагрузки и отчёт](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/cf2dbaf230baffb4a1664f6286781c6a0fc1c05d/docs/rendering/scene/retained-render-work.md) сохраняют исходные сравнения, включая [CSV CPU-компилятора](material-program-benchmark.csv). Они не являются результатами текущего main.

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

Режим `benchmark` печатает JSON-строки раундов. Сравнивайте парные измерения на одинаковом вводе, не только минимумы. Соберите без sanitizers:

```sh
g++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread \
  -Iupstream/runtime/runtime/include -Iupstream/runtime/runtime/src -Iupstream/runtime/core/runtime/include \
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
cargo test --manifest-path upstream/runtime/core/engine/vulkan/Cargo.toml \
  --locked --offline --features shader-fixtures \
  --target-dir "$AGENT_OUT_DIR/retained-vulkan" --lib -- \
  --skip wsi::tests --skip commands::queue::tests \
  --skip commands::packet::tests::detailed --include-ignored --nocapture
AT1_UI_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 CXX=g++ python3 -m pytest -q \
  tests/rendering/textures/test_native_texture_cache.py \
  tests/rendering/presentation/test_present_capture.py
```

## Границы проверки

CPU и Vulkan fixtures подтверждают только исполненные случаи. Для перехода в бой и игрового маршрута используйте [PLAYER](../../testing/native-player-baseline.md) с одинаковым вводом, разрешением, ресурсами и состоянием pipeline cache. Отдельно измеряйте допуск ресурсов, подготовку текстур, запись, GPU и появление новых изображений. Захват и трассировку выполняйте отдельным прогоном.

[Отчёт конкретной ревизии](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/cf2dbaf230baffb4a1664f6286781c6a0fc1c05d/docs/rendering/scene/retained-render-work.md#зафиксированная-проверка-и-оставшиеся-границы) содержит прежние результаты и ограничения sanitizer/CI; его ошибки и пропуски не являются текущим статусом.
