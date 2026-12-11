# Исходные изображения и палитры

[Сохранение подготовленной работы](retained-render-work.md) описывает точные
зависимости views, отложенное разворачивание пикселей, бюджеты и проверки.

Игровой автор публикует identity, формат, размеры и линейные байты.
`hw::native_image::Registry` связывает их с неизменяемой revision. Draw
удерживает явные ImageSource/PaletteSource или SurfaceId; TEX0 задаёт политику
выборки. Разные mip, части и банки получают собственные ключи.

| Источник | Нативная граница |
|---|---|
| Texture Manager | `at1_texture_manager.hpp`, object/part/bank и готовность |
| TIM и preload | `at1_texture_construction_source.hpp`, `at1_tim2_transfer.hpp`, CPU conversion и публикация |
| HiP и Qmap | `at1_hip_textures.hpp`, `at1_qmap_atlas.hpp`, Shape/atlas и ячейки |
| Глифы и UI | `at1_glyph_cache.hpp`, `at1_ui_texture_source.hpp`, immutable pages, sprite/quad |
| Фоны и видео | `at1_backdrop_source.hpp`, `at1_fmv_hooks.hpp`, CT24/RGB и decoded RGBA |

## Публикация и готовность

Проверяйте исходный автор при первой активации и после записи его кода.
Динамические значения проверяются при публикации. `Upload` принимает
точную длину пикселей для `width`, `height`, `format`; consumer получает
собственные байты до возврата. Повтор прежних samples сохраняет lease.
Draw удерживает версию при смене, retire и повторном использовании RAM.
Открытый raster batch продолжает читать свои leases. Записи в поверхности,
feedback и capture остаются отдельными границами порядка.

Image/palette readiness подтверждается только принятой публикацией.
Конструктор сбрасывает изменяемую часть до первого CPU callback. Eager owner
публикует на готовности, deferred owner — у первого реального потребителя.
FONT01 сохраняет committed bank `+306` перед перекрашиванием. Requested bank
`+304` хранит отдельный игровой выбор. Retire и изменение samples снимают
готовность. Сброс Texture Manager отзывает его descriptors и glyph owner.
Замена RAM либо GPU отзывает все семейства.

HiP сохраняет CPU chunk lookup и маленький plugin handle. Load callback
доставляет один запрос до flush. `WorldResources` индексирует диапазон
samples; запись между callback и flush входит в публикацию. Запись
невыбранного цвета или тех же байтов сохраняет image/palette revisions.
[HiP](../textures/native-hip-textures.md).

[`native_screen_plan.py`](../../../tools/native_screen_plan.py) связывает 40 живых
мест вызова `10D954` с готовностью опубликованных image/palette. Генератор
проверяет коды ветвей и delay slot и убирает старые вызовы до записи C++.
Старые продолжения и диапазон `10D804..10DD30` не исполняются.
Descriptors `2/3/4` выбирают [display/capture SurfaceId](../presentation/native-display-resources.md).
Для обычного image readiness placement `+0/+4` не читается.
Слоты 2/3/4 проверяют текущий binding нативной поверхности, а не публикацию
TIM2. Для этих direct-color ресурсов CLUT не требуется; `+96/+100` не
читаются и не используются для повторного upload. Без живого binding
операция отвергается на границе native owner, а не переходит к чтению RAM.

## Материал, кэш и текстуры

`native_image_binding.hpp` проверяет формат и полноту view. CT32/CT24/CT16/CT16S
сохраняют TEXA/AEM, alpha expansion и CLAMP. Indexed formats получают
явную палитру. Частичная публикация наследует неперезаписанные entries.
Повторный выбор image/palette/mips возвращает существующий texture lease.
Vulkan разворачивает палитру в sampled RGBA8. Hardware sampler обслуживает
обычную фильтрацию; region/точные alpha thresholds используют требуемую
выборку и округление. Анизотропный отпечаток сохраняет направленные позиции.

World и Screen удерживают подготовленное неизменяемое описание текстуры.
Проверка coverage, ячейки атласа и совпадения готового префикса использует
его пиксели и метаданные без выделения sampled image. Для World первый
реальный растровый потребитель вызывает `TextureDecoder::image` после
отказов по coverage, границам и floor clipping. Тогда создаётся изображение
и ставится его загрузка; следующие потребители используют тот же ресурс.
Это относится к исходным текстурам и заменам. CPU-декодирование, необходимое
для точной классификации материала, остаётся частью подготовки.

`TextureDecoder` различает cache hold и живой consumer lease. Вытеснение
снимает только первый. Повторный запрос использует живой decoded image,
учёт его байтов завершается при последнем освобождении. Тот же контракт
действует для stock mip chains и DDS. HD lookup и locale precedence читают
owned samples, фиксированные filename keys защищают совместимость artwork.
[HD-текстуры](../../content/textures/hd-textures.md).

## Видео, фон и восстановление

Один decoded image удерживается всеми полосами кадра. Очередь объединяет
смежные столбцы с одинаковой аффинной проекцией до начала потребления.
V, Z, альфа и фаза выборки приходят от автора. В фоне `old/current` каждая
полоса удерживает свою revision до draw; нейтральное изображение пишет RGB
с сохранением alpha/Z. Checkpoint восстанавливает image/palette records
по ключам и значениям, поверхности — по ID и плоскостям.
[Фон](native-title-backdrop.md) · [Время жизни](native-resource-lifetimes.md).

## Проверки

- Для исходного AOT сравните bytes, selectors, callbacks, выход после yield, retire и отказ при записи исходного кода. Удалённые SDK entries должны завершать обработку до изменений CPU.
- [Resource runtime](../../../tests/rendering/resources/test_native_resource_runtime.py) проверяет CT32/24/16/16S, indexed palettes, partial inheritance, versions, SurfaceId feedback/capture, checkpoint, отказы и PABE/FIX/DATE при 1×/2×. Retail quad проверяет независимый выбор разных owners с одинаковым TEX0.
- [Texture cache](../../../tests/rendering/textures/test_native_texture_cache.py) сравнивает живые leases, eviction, reuse, обновление revisions, фактические GPU allocations и pixels.

[Владельцы сцены](../native-render-ownership.md) · [QA PLAYER](../../testing/native-player-baseline.md).
