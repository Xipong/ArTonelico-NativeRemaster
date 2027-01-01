# Нативные поверхности основного дисплея

[`Owner`](../../../upstream/runtime/core/runtime/include/at1_display_resources.hpp) создаёт две ColorId и
общую DepthId на display lifetime. Размер и формат приходят от владельца.
Новая инициализация получает новые IDs, а уже опубликованные кадры удерживают
прежний `DisplayResources` lease. Совпадение прежних GS-адресов не связывает
независимые ресурсы.

## Исходный автор

[`native_graphics_plan.py`](../../../tools/native_graphics_plan.py)
связывает publisher `0x33ef60` с
[`at1_display_source::publish`](../../../upstream/runtime/runtime/include/at1_display_source.hpp).
Проверяйте retail ELF, исходные тела `0x183cfc`, `0x106320`, `0x10682c`, три
прямых caller и census указателей. `source_memory_revision` инвалидирует
проверки соответствующих диапазонов после записи или замены RAM. Динамические
поля и caller проверяются при каждом bank switch. Контракт исходного дисплея —
640×448, RGB24, Z16, interlaced field mode.

Reset CRT выполняется перед публикацией material на `0x106584` и двумя
turn для счётчиков 0 и 1. Обычный кадр публикует текущий счётчик перед его
увеличением. В исходном порядке сохраняются VBlank, счётчик кадра и
housekeeping, включая visible GPR, HI/LO, stack writes и instruction budget.
Удалённые SDK continuations отвергаются до исполнения.
[Boot stage](../../../tools/native_screen_plan.py).

| Поле `Turn` | Источник |
|---|---|
| `resources` | Immutable lease на пару ColorId и DepthId |
| `draw_bank` / `present_bank` | Младший бит счётчика / противоположный банк |
| `viewport` / `scanout` | Размер изображения / исходная field policy |
| `clear` | Разрешение, исходные RGBA и Z. Без очистки содержимое и последнее значение цвета остаются доступны |
| `serial` | Монотонная публикация владельца |

## Показ и выборка

Последний принятый `Turn` формирует `DisplayPicture` с SurfaceId, размером,
токеном и временем EE. Поздние bank switch и init сохраняют уже выбранный
кадр. Смена банка публикует один `pace_picture`, повтор того же банка не
добавляет новый. Пустая публикация продвигает пустой turn. CSR reset отзывает
текущий источник и FIFO. CSR/IMR и VBlank принадлежат игровой синхронизации;
renderer выбирает владельца картинки по `SurfaceId`.

У автора `0x10D1EC` прочитанный на `0x10D21C` счётчик задаёт descriptor 2
как `colors[(counter & 1) ^ 1]`, descriptor 3 как `colors[counter & 1]`.
Каждая итерация фиксирует свой выбор отдельно. Новая display lifetime
очищает оба binding. Checkpoint восстанавливает точные IDs, в том числе
между итерациями. Стандартный, растянутый и зеркальный спрайт закрепляют
`TextureSource.surface`; ранее записанный draw сохраняет свой ID после смены
банка/descriptor. Частичное самочтение замораживает цвет после предыдущих
writers. Полный native copy между одинаковыми проекциями хранит физические
texels и боковые области. Point sprites с доказанным footprint преобразуют
half-texel coordinates в edge coordinates с последней колонкой и отражением.

## Жизненный цикл и сохранения

[`system.cpp`](../../../upstream/runtime/runtime/src/system.cpp) сохраняет
source owner до графического состояния. При загрузке owner получает новую эпоху
RAM с восстановленными идентификаторами, lifetime, serial и clear state.
Следующий `0x10682c` продолжает работу. Другой ELF сбрасывает владельца.
`gpu::surface_state` хранит цвет отдельно, общую глубину по одному ID.
Отдельная R32-плоскость нужна для значения, которое нельзя восстановить
из D32, включая независимые старшие биты. Vulkan восстанавливает native
planes передачей или depth clear. Resize использует тот же resampler
с обеими проекциями. [Время жизни](../scene/native-resource-lifetimes.md).

## Захват изображения для перехода

StoreImage `0x134420` выбирает `colors[counter & 1]` и публикует диапазон
плиток 16×16 до следующей границы планировщика. Новый диапазон снова читает
счётчик. `CaptureSpan` удерживает owner, SurfaceId и диапазон. Совпадающие
FIFO-позиция, разметка и банк делят readback. `scene_read_color` удерживает
точную версию; последующий writer использует COW.

`CaptureReadback` упаковывает RGB24 в порядке плиток, начиная с запрошенной
плитки. Плитка 1119 даёт 768 байт, полный снимок — 860160 байт. Проекция
берёт исходный sample zero `x + 0.5 / scale`, включая 2× и widescreen.
Логическая публикация в RAM удерживает квитанцию байтов, backdrop — lease
полноразмерного цвета. Точный readback требуется при чтении пересекающихся
байтов. [RGB24 и RAM](../native-render-ownership.md#rgb24-capture-и-гостевая-ram).

## Проверки

- [Исходный дисплей](../../../tests/rendering/presentation/test_native_display_source.py) сравнивает AOT и публикацию, все CPU/RAM и stack writes, обе чётности, clear, смену lifetime, точный выбор между итерациями, restore и отзыв code proof.
- [Графический boot](../../../tests/rendering/presentation/test_native_graphics_boot.py) проверяет reset/material/display, исходные artistic defaults, bookkeeping и отказ retired entry points.
- В [Vulkan fixtures](../../../tests/rendering/presentation/run_native_motion_prefix_vulkan.py) используйте `native-display-surfaces` для банков и общей глубины, `native-surface-feedback` для 1×/2× frozen feedback и физических side pixels, `native-surface-capture`/`native-surface-capture-2x` для RGB24, reuse, resize и restore. Сравните полные RGBA/R32/D32 и удержанную старую версию.

[Исходный census SDK и ранние форматы](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/rendering/presentation/native-display-resources.md) ·
[Тайминг показа](presentation-timing.md).
