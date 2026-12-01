# Исходные изображения и палитры

Игровой автор передаёт image identity, формат, размеры и линейные байты.
Нативный registry владеет изображением и его revisions. Draw выбирает
явный ImageSource/PaletteSource или SurfaceId; TEX0 не ищет владельца
по физическому адресу.

## Авторы

| Источник | Нативная граница | Публикация |
|---|---|---|
| Texture Manager | `at1_texture_manager.hpp` | Source object, part и bank, изображения и палитры |
| TIM constructors | `at1_texture_construction_source.hpp` | CPU conversion и публикация готовых image/palette samples |
| TIM2 preload | `at1_tim2_transfer.hpp` | Полное линейное изображение и точная палитра |
| HiP | `at1_hip_textures.hpp` | Материалы и банки исходного Shape |
| Qmap | `at1_qmap_atlas.hpp` | Исходный атлас и границы ячейки |
| Глифы | `at1_glyph_cache.hpp` | Неизменяемые страницы исходного glyph owner |
| UI sprite и quad | `at1_ui_texture_source.hpp` | Явная привязка образа и палитры к фактическому автору |
| Фоны и переходы | `at1_backdrop_source.hpp` | Полоса CT24 либо RGB в именованную поверхность |
| Видео | `at1_fmv_hooks.hpp` | Целый decoded RGBA-кадр и исходные geometry/material operands |

Точные пути адаптеров и их проверки находятся в
[карте проекта](../../PROJECT_MAP.md). Проверка исходного кода выполняется
при холодной загрузке или первой активации и кэшируется до записи в его
диапазон. Динамические значения проверяются на границе публикации.

## Формат публикации

`at1_tim2_transfer::Upload` содержит только SourceIdentity, width,
height, format и pixels. Длина pixels должна точно соответствовать
формату и размерам. В публикации нет GS block, pitch или placement.
Consumer принимает собственную копию данных до возвращения управления
исходному автору.

`hw::native_image::Registry` связывает ключ источника с неизменяемым
снимком. Повторное содержимое сохраняет image lease; изменившиеся данные
создают новую revision. Mip, часть и банк остаются разными ключами.
Уже записанный draw продолжает удерживать свою версию после публикации
новой, retire или повторного использования исходного CPU-адреса.

Глифовый owner и HiP больше не размещают текстуры в графической памяти.
Оставшийся CPU resource lifecycle сохраняет исходные selectors,
callbacks, результаты и continuation. Он не предоставляет альтернативный
renderer или источник пикселей.

HiP сохраняет реальные CPU chunk lookup и выделение малого plugin handle.
Конфигурация общего пула видеопамяти и зависевший от неё one-shot mode удалены
вместе с полями старых списков. Callback загрузки ставит нативного владельца
в очередь один раз до фактического flush. Подписка на страницы CPU payload
возникает при подготовке; уведомления обычных EE stores и native RAM writes
меняют их revision. Flush копирует только изменённые или ещё не опубликованные
samples. Запись между callback и flush входит в эту публикацию. Замена RAM
или GPU снимает готовность, а retire освобождает все image/palette keys этого
владельца. Это состояние не восстанавливает прежнее физическое размещение.

Конструкторы сохраняют выделение CPU-буферов, копирование и преобразование
цветов. Eager owner публикует завершённое изображение; deferred owner оставляет
его следующему реальному потребителю. Поля прежнего размещения `+0/+4`, их
распределитель и адресные биты sampler policy больше не участвуют. Повторный
конструктор сбрасывает готовность именно изменяемой части ресурса до первого
CPU callback. Готовность возникает только после успешной нативной публикации.

Перекрашивание FONT01 сохраняет признак ранее опубликованной палитры по
committed bank `+306`, затем снимает готовность и преобразует CPU samples.
Requested bank `+304` не подменяет этот выбор. После замены RAM кэш готовности
пуст; следующий потребитель публикует восстановленные samples. Уже принятые
draw продолжают удерживать прежние immutable leases.
## Готовность исходного изображения

`at1_texture_manager::image_ready` и `palette_ready` проверяют подтверждённую
публикацию исходного descriptor, части и запрошенного банка. Готовность
появляется только после принятого `at1_tim2_transfer::publish`. Retire,
изменение исходных пикселей и замена RAM снимают готовность; следующий
потребитель публикует необходимые данные заново. Поля descriptor `+0/+4`
не участвуют в этом решении. Поля `+304/+306` сохраняют игровой выбор
запрошенной и опубликованной палитры.

`instrument_texture_residency_units.py` аутентифицирует все 74 исходных
вызова `10D954`, заменяет оставшиеся условия авторов на native readiness
и удаляет семейство `10D804..10DD30` целиком. Конечный census запрещает
вызовы его entry и continuation из любого скомпонованного модуля.
Нативные battle numbers также не ведут таблицу страниц или счётчик LRU.
Дескрипторы `2/3/4` выбирают собственную display/capture SurfaceId и не
проходят через публикацию обычного изображения.

## Материал

`native_image_binding.hpp` проверяет формат и полный view изображения.
CT32/CT24/CT16/CT16S сохраняют исходные alpha expansion, TEXA/AEM и
CLAMP. Для indexed форматов выбирается явная палитра. Частичная палитра
наследует только неизменённые entries предыдущего снимка; последующие
записи не меняют палитру принятого draw.

Рендерер разворачивает палитру и загружает RGBA8 mip-уровни в одну
sampled texture для каждой версии материала. Обычная билинейная выборка
использует аппаратный sampler. Карты регионов и материалы с точным
порогом альфы сохраняют авторские координаты и округление.
Анизотропный отпечаток сохраняет направленные позиции выборки и использует
аппаратную билинейную фильтрацию для поддерживаемых координат.

`at1_hd_textures::Consumer` получает те же owned image/palette snapshots.
DDS lookup, localization precedence, decoded pixels и budgets не используют
теневой массив GS, page epochs или адресные lookup. Формат имён существующих
DDS-паков остаётся форматом ресурса: ключ вычисляется из owned samples,
без создания framebuffer или transfer backend. Frozen filename keys в
тестах защищают совместимость самого набора artwork с его именами.

Совпавшие TEX0 address bits у разных SourceIdentity не объединяют их.
Отсутствующий owner, неверный формат или неполный view отклоняются до draw.
Нативный scanout требует опубликованную SurfaceId.

## Видео и фон

Один decoded movie frame публикуется целиком. Исходный writer сохраняет
число спрайтов, XY/Z, V, alpha, phase и flush boundaries; U переводится
из локальной полосы в координаты целого кадра. Повторный кадр использует
свою immutable revision, изменение пикселя публикует новую. CPU decode,
звук, игровой темп и исходные продолжения остаются у прежних авторов.

Фоны используют [общую публикацию](native-title-backdrop.md). В паре
`old/current` каждая полоса удерживает свою revision до завершения draw.
Нейтральное изображение пишет RGB в display surface, сохраняя alpha/Z.
Capture получает RGB из именованной GPU-поверхности напрямую.

## Состояние и удалённые пути

Состояние сохраняет owned image records, палитры и нативные surface values.
Новый registry восстанавливается из ключей и содержимого, без размещения
в GS. Полный контракт — [время жизни ресурсов](native-resource-lifetimes.md).

Удалены IMAGE/copy/download API, 4 MiB memory и её CPU shadow, swizzle/page
таблицы, packed CLUT, transfer shader и materialize/import/export bridge.
`native_canvas.wgsl` содержит только нативную отрисовку canvas. Запрос
неподдержанного старого transfer завершается явной ошибкой. Переключателя
на старый путь нет.

## Проверки

- Source AOT suites проверяют bytes, selectors, очередь, side effects,
  yield/resume, retire и изменение исходного кода.
- `tests/rendering/resources/test_native_resource_runtime.py` исполняет
  настоящие native material/image owners и GPU renderer. Проверяются
  CT32/24/16/16S, indexed palettes, partial inheritance, immutable versions,
  SurfaceId feedback/capture, checkpoint, отказы и PABE/FIX/DATE при 1×/2×.
- Тот же runtime fixture получает данные настоящего retail quad writer;
  одинаковый TEX0 при разных owners не меняет выбор образа.
- HD tests защищают DDS keys, source snapshots, alpha/palette conversion,
  locality/precedence, budgets, GPU residency и ошибки allocation.
- Native scene fixtures отдельно проверяют shared Z, resize, retained
  colors, dialogue/portrait и материал на QHD.
- Source geometry fixtures сверяют ordinary image/palette callbacks при
  намеренно противоречивых старых placement fields; отдельные случаи
  проверяют display/capture aliases и отказы старых residency continuation.
  SDK fixture исполняет все удалённые entry семейства и проверяет, что
  ни один не меняет CPU или запускает прежний механизм размещения.

Компонентный readback не подтверждает игровой маршрут или время кадра
Windows PLAYER. Для этого используется одна собранная версия и одинаковый ввод.
