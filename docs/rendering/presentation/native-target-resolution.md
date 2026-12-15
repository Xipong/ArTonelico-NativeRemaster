# Нативная сцена и разрешение вывода

Каждый показ получает именованный ColorId и завершённую immutable версию
цвета. `hw::scene_picture` выбирает этот ресурс; `scene_seal_texture`
удерживает его до завершения потребителей. Оконный blit читает текстуру.
Памяти GS, packed resolve и запасного графического пути нет. Отсутствие
обязательного владельца или невозможность получить его поверхность — ошибка.

`post_present` фиксирует source frame и aspect. `SceneDisplay` хранит
ColorId, логические размеры и source token. `encode_picture`, UI, capture
и pointer используют ту же версию и фактический fitted viewport.
`present_again` повторяет blit удержанного источника: новый draw не
потребляется, повторный source ACK не появляется.

## Размер и проекция

Настройка Render scale меняет плотность рисования. Размер каждой оси:
`ceil(fitted × percent / 100)`. Например, центрированная 4:3 область
1920×1440 при 125% получает цель 2400×1800. Исходная геометрия, движение,
материал и порядок команд при этом сохраняются. Ролик имеет свой aspect;
следующая сцена получает следующую подготовленную проекцию.

Цвет и глубина принадлежат конкретной lifetime дисплея. При смене extent
их переносит `native_surface_resample.hpp` вместе с канонической D32
и состоянием отложенного integer-экспорта. Частичная запись в следующий банк не заменяет
текущий завершённый источник. Уже выданная версия остаётся неизменяемой.
Явный `PS2_SCALE` используется в headless fixtures для проверки плотности;
PLAYER выбирает цель по drawable, fitted viewport и Render scale.

Если ОС увеличивает drawable и запрошенная плотность больше не укладывается
в лимиты Vulkan, уменьшается только внутренний растр. Область показа,
проекция и координаты ввода по-прежнему соответствуют фактическому
drawable. Когда размеры снова позволяют, растр возвращается к Render scale
без изменения настроек. При запуске и явном применении настроек проверка
запрошенной плотности по-прежнему строгая.

<a id="effect-compatibility"></a>
## Материалы и промежуточные поверхности

| Случай | Владелец и проверка результата |
|---|---|
| CT32/CT24/CT16/CT16S, индексные изображения | Явные ImageSource и PaletteSource; формат определяет декодирование и TEXA/AEM, а не адрес. `tests/rendering/resources/test_native_resource_runtime.py` сверяет точные pixels, palette inheritance и lifetime. |
| AFAIL, DATE, PABE, маски | Нативные шейдеры сохраняют исходные alpha/depth правила. `tests/run_native_afail_vulkan.py`, PABE в native resource runtime и material cases scene-seal сравнивают цвет и глубину. |
| RGB24 фон | `SurfaceUpload` обновляет RGB именованного ColorId. Alpha и обе depth planes остаются прежними; `tests/rendering/presentation/test_native_rgb_surface_vulkan.py` проверяет также края и удержанный источник. |
| Самочтение и копирование | SurfaceId выбирает конкретную версию после предыдущих записей. Frozen feedback удерживает её при последующей записи в тот же owner. Motion fixture проверяет partial/full copy, capture и resize при 1×/2×. |
| CT16 эффекты | Источник и назначение — нативные поверхности со своими IDs и форматами. Читатель получает нужную revision, исходные UV, TEXA и Z; совпадение старых адресов не объединяет ресурсы. |
| Source-over и overbright alpha | Scene-seal проверяет signed arithmetic, destination alpha, DATE, bit masks и wrap. Снимок destination относится к нужной позиции в очереди. |
| Point, line, полосы и feedback sampling | `tests/run_qmap_apron_vulkan.py` проверяет исходное покрытие, плотный apron и чтение предыдущего цвета. Порядок источников нельзя заменять допуском по номеру кадра. |
| Фильтрация | `tests/run_pc_scene_anisotropy_vulkan.py` сравнивает production shader с численным эталоном. Выбор фильтра и mip определяется материалом, а не разрешением окна. |

Группировка draw не пересекает изменение источника, смену материала или
чтение назначения. Перенос HSE охватывает автора временной поверхности
и всех её читателей. Контракты исходных авторов и continuation находятся
в [инвентаризации HSE](../hse/effect-mode-inventory.md) и
[описании mode 5](../hse/native-mode5.md).

## Видео, UI и переходы

Декодер публикует целый RGBA-кадр. Исходный общий sprite writer сохраняет
цвет, XY/Z, V, phase и порядок столбцов; U получает смещение в целый image.
Все draw удерживают этот image owner. Перестройка DMA IMAGE цепочек и
выделение прежних столбцовых буферов удалены. Подробности и исходные
проверки — в [контракте видео](native-movie-streaming.md).

UI использует именованный target и source-owned atlas либо native canvas.
Потребитель принимает типизированный draw и обязательного владельца его
ресурсов. Фоны меню и Новая игра публикуют исходные CT24-полосы или
RGB24 в native target; специального whole-title compositor нет.

<a id="audit-source-routing-over-a-windows-gameplay-window"></a>
## Покадровый аудит в PLAYER

```powershell
Start-Process .\ArTonelico.exe -ArgumentList '--no-hd','--scene-audit','25000,25500' -Wait
python tools/summarize_pc_scene_audit.py user-data/logs/launcher-PID-TICK.log --frames 25000,25500 --require-complete
```

Подставьте фактические user-data, PID и TICK. Диапазон примера —
историческое окно открытия, не универсальный таймкод. Анализатор должен
происходить из той же SOURCE ревизии. Текущие записи используют `route=native`
или `route=source-import`; отчёт сохраняет их как `native`, `source_import`
и группы причин `source_imports`. Обязательное `fitted=WIDTHxHEIGHT+X,Y`
задаёт фактическую область показа; одного размера промежуточной цели недостаточно.
Для действительно широкого QHD/125% окна доступно требование
`--require-native-wide '3200x1800->2560x1440+0,0'`.

Сопоставляйте source token, выбранный ColorId/generation, фактический
fitted и соседние lossless-захваты. Повторный blit одного источника не
создаёт новый игровой кадр. Пропущенная строка аудита не доказывает
ни показ, ни исчезновение слоя. Показы подтверждает успешный present ACK;
точные pixels — drawable capture.

Маршрут приёмки: поле → диалог → бой → меню → переход и поздняя карта,
16:9 и контрольный 4:3, 100% и 125%, вход/выход из видео. Компонентные
проверки Linux Vulkan не заменяют этот прогон Windows PLAYER.
Тайминг снимайте [отдельно](presentation-timing.md#что-измерять-отдельно),
без scene audit и readback в измеряемом окне.

[`test_video_options.py`](../../../tests/rendering/presentation/test_video_options.py)
проверяет проценты, округление и пределы цели;
[drawable capture](native-present-capture.md) — конечные pixels blit.
Время жизни ресурсов описано
[отдельно](../scene/native-resource-lifetimes.md).
