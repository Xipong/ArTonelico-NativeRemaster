# Нативные одиночные и слоёные HSE-эффекты

Профиль at1-native-pc-v1 строит effect_author::Group до записи геометрии для одиночных 0/6/7 и слоёных 1/2/8/9/10 при unsigned subtype ≥2/11/13–16/33–35. Группа владеет арендой TIM, целью, сетками, материалами, камерой и порядком проходов. [Таблица source modes](effect-mode-inventory.md)

## Владельцы и сохранённая семантика

| Ответственность | Владелец |
| --- | --- |
| Классификация семейств | `engine/include/at1/effect_modes.hpp` |
| План слоёв и surface consumers | `engine/include/at1/effect_recipe.hpp` |
| Прямая float-геометрия HSE | `engine/include/at1/effect_hse_projected.hpp` |
| Точная тригонометрия ограниченного HSE-домена | `engine/include/at1/effect_trig.hpp` |
| Исходные камеры и проекция | `engine/effect_projection.cpp` |
| Snapshot ресурсов и проверка источника вызова | `runtime/include/at1_effect_recipe_binding.hpp` |
| Приём целой группы реальным render owner | `runtime/src/render/authored_effect_ingress.cpp` |
| Продолжения и состояние материала принятых участков | `runtime/include/at1_effect_graph_cut.hpp` |
| Source clear, target restore и четыре surface consumers | `runtime/include/at1_effect_surface_source.hpp` |
| Прямоугольник, strip и indexed quad из source records | `runtime/include/at1_surface_geometry_source.hpp` |
| Выбор текстуры | `runtime/include/at1_surface_source.hpp` |
| Аутентификация AOT и постановка hooks | `tools/instrument_authored_effect_units.py` |

Пути таблицы относятся к upstream/runtime, кроме tools/. Color/depth IDs и аренды задаёт upstream/runtime/core/runtime/include/at1_surface_resources.hpp. Исходные setup/update и callbacks исполняются один раз и в исходном порядке.

## Допуск и материалы

| Участок | Условие и поведение |
|---|---|
| Слоёный план | Сохраняет leading/middle/trailing, подавление внешних слоёв, предыдущие cels, tint/alpha, half/full и отрицательную фазу subtype 15/16. У subtype 13 исходная запись средней alpha требует flags[11] |
| Opacity | Группа требует actor+130=0 и подтверждённую 128/128/1 policy. Дополнительный fade остаётся у источника с его RGBA5551/Z32 и dithering/test. Прямой HSE сохраняет затухание частей без промежуточного квантования |
| Белый wrapper | Blend byte 1, исходный (128,128,128,255), opacity через TEXA. coverage_source_over_rgb удерживает alpha назначения и смешивает RGB с A/128, включая A>128 |
| Destination read | Однократное покрытие позволяет ordered attachment read. Перекрывающиеся прямоугольники читают предыдущий результат. Двойное покрытие или неподдерживаемая цель требуют один снимок исходного цвета с учётом scissor и апертуры |
| Снимок | 4 байта на тексель, план переиспользуется для той же пары attachments. Интерполяция читает текущую цель. Для цели без input attachment план берёт удержанную геометрию и позу. Если у исходного изображения нет флага `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`, для копирования используется режим `nearest` |
| Scratch material | source_over_replace_alpha заменяет alpha последней частью и сохраняет смешанный RGB. nonzero_color_or_alpha различает покрытый чёрный пиксель и clear, включая прозрачное перекрытие |
| Direct HSE | При alpha=128 и допустимой projected flags[5] путь 0x127A0C → 0x127ABC создаёт ImageQuad из float-геометрии, pivot, UV и зеркальности. Различает два угла и strip из четырёх. Сохраняет context matrix, VF20–23 и исходную точность поворота |
| Отказ | Неизвестный HSE/TIM, неподтверждённая камера, неполная поза, неподдержанное окно палитры или blend отклоняют целую группу до cutover |

## Проекция и запись состояния

К трем границам direct dispatch и к layered author привязаны исходные продолжения. Принятая группа переиспользует локальный mesh, а GPU проецирует его на выбранное игровое время. WorldMaterial передаёт унаследованные параметры. Проверка непубликованной пачки допускает замену фигур её графом только в исходном порядке. Смена цели, чужой draw и наблюдение кадра ограничивают план.

Аутентификация связывает тела, таблицы и predecessor hooks при холодной активации. Запись в эти диапазоны отзывает proof. Динамические входы проверяются в точке использования. После yield автор продолжает по исходным PC/SP/RA, потоку и фазе с прежними ресурсами. Checkpoint хранит surface IDs, содержимое целей и выбранную текстуру. При загрузке сохранённые пиксели остаются на поверхности, а следующий вызов снова получает её как текстуру. [Передача позы](ordered-pose-handoff.md) · [Владение рендером](../native-render-ownership.md)

## Воспроизводимые проверки

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_game_source_bindings.py --suite test_instrumentation_composition.py \
  --suite test_instrument_authored_effect.py --suite test_effect_recipe.py \
  --suite test_effect_plain_plan.py --suite test_effect_projected_hse.py \
  --suite test_effect_projection.py --suite test_retail_effect_author.py \
  --suite test_effect_surface_source.py \
  --output "$results"

# С AT1_ELF, AT1_SYSTEM_MENU_GENERATED, AT1_LINUX_VULKAN_ROOT и Vulkan:
python -m pytest -q tests/rendering/effects/test_effect_plain_family_vulkan.py \
  tests/rendering/effects/test_surface_compositor_vulkan.py tests/rendering/effects/test_effect_renderer_vulkan.py \
  tests/rendering/effects/test_effect_wave_family_vulkan.py
```

| Проверка | Результат |
|---|---|
| AOT и source witnesses | Точный dispatcher, projector, порядок callbacks, material/state и admission. test_plain_cut_ownership и test_pooled_hse_motion_retail проверяют границы cut и позы |
| test_effect_surface_source.py | Авторы 0x1799B0/0x179EA0/0x17A990/0x17ABD8, четыре leaves, clear/restore и consumers 0x1119F0/0x111F58/0x1122A8. Отдельно mode 36/37 args и capture slot 4 (RGBA5551 512×256 или 256×256) |
| Нативный Vulkan | RGBA/depth для half/full, 4:3 и widescreen. Отрицательные случаи меняют геометрию, порядок, материал, depth и выделение целей |
| PLAYER | Живой японский маршрут и отдельная проверка времени кадра, включая продолжение каждого эффекта. [Маршрут](../../testing/native-player-baseline.md) |
