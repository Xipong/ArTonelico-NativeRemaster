# Нативные одиночные и слоёные HSE-эффекты

Штатный профиль `at1-native-pc-v1` передаёт одиночные **0/6/7** и слоёные
**1/2/8/9/10 при unsigned subtype ≥2/11/13–16/33–35** нативному автору
до записи исходной геометрии. Dispatcher setup/bracket
продолжает исполняться. `effect_plain_recipe.hpp` получает собственные
значения effect/actor, исходную HSE-позу, аренды TIM и матрицу камеры.
Результат — обычный `effect_author::Group`: поколения поверхностей,
геометрия, материалы и порядок проходов. Vulkan renderer не получает mode ID.

EE выполняет исходный игровой вызов и публикует его материалы, временные
поверхности и готовые фигуры. Проверка ещё не опубликованной пачки разрешает
заменить пиксели одной непрерывной последовательности авторским графом.
Смена цели, независимый draw и наблюдение текущего кадра сохраняют исходный
порядок записи. Графический пакет и ожидание растеризации на EE не требуются.

## Владельцы и сохранённая семантика

| Ответственность | Владелец |
| --- | --- |
| Классификация семейств | `engine/include/at1/effect_modes.hpp` |
| План слоёв и surface consumers | `engine/include/at1/effect_plain_recipe.hpp` |
| Прямая float-геометрия HSE | `engine/include/at1/effect_hse_projected.hpp` |
| Точная тригонометрия ограниченного HSE-домена | `engine/include/at1/effect_trig.hpp` |
| Исходные камеры и проекция | `engine/effect_projection.cpp` |
| Snapshot ресурсов и проверка источника вызова | `runtime/include/at1_effect_recipe_binding.hpp` |
| Приём целой группы реальным render owner | `runtime/src/render/authored_effect_ingress.cpp` |
| Продолжения и состояние материала принятых участков | `runtime/include/at1_effect_graph_cut.hpp` |
| Source clear, target restore и четыре surface consumers | `runtime/include/at1_effect_surface_source.hpp` |
| Прямоугольник, strip и indexed quad из source records | `runtime/include/at1_surface_geometry_source.hpp` |
| Выбор текстуры и сохранение активной source continuation | `runtime/include/at1_surface_source.hpp`, `runtime/include/at1_effect_graph_state.hpp` |
| Аутентификация AOT и постановка hooks | `tools/instrument_authored_effect_units.py` |

Все пути таблицы находятся внутри `upstream/runtime`, кроме `tools`.
Идентичность и аренду color/depth attachments задаёт
`native/at1_surface_resources.hpp`.
Исходные setup/update handlers, публикация alpha в effect, изменения
живого actor и загрузка изображений остаются в исходном порядке. Их
материальные результаты передаются через `WorldMaterial`. Нативный план
не выполняет игровые изменения второй раз.

Планировщик учитывает leading/middle/trailing, подавление внешних слоёв,
выбор предыдущих cels, преобразование tint и alpha к исходным байтам,
half/full layout, отрицательную фазу subtype 15/16 и unsigned выбор mode 10.
У средней alpha subtype 13 исходная branch-likely запись выполняется
только при `flags[11]`; без этого условия перенос меняет состояние actor.

## Материалы и прямой HSE

Неаддитивный wrapper временно задаёт исходный цвет `(128,128,128,255)`
и переносит opacity в TEXA. Результат — белый слой с маской исходной
поверхности. Нативный `coverage_source_over_rgb` выражает этот consumer
явно: сохраняет alpha назначения и вычисляет RGB с фактором `A/128`,
включая `A>128`. Для прямоугольника, который покрывает каждый пиксель максимум
одним фрагментом, Vulkan читает текущий цвет из вложения в порядке растеризации.
Перекрывающиеся прямоугольники читают результат предыдущего слоя. Для
сложенной геометрии обе грани читают один снимок исходного цвета.

Явное копирование используется для снимка, если геометрия может покрыть
пиксель дважды или цель не поддерживает ordered color attachment read.
Границы копии учитывают геометрию, scissor и широкую апертуру. Внутренний
снимок занимает 4 байта на тексель и используется повторно. При выводе
интерполированного кадра читается его текущая цветовая цель. Импортированная
цель без `CopySrc` допускает ближайшую выборку при записи снимка.

Scratch producer использует `source_over_replace_alpha`: RGB смешивается,
а alpha заменяется последней частью, в том числе прозрачной. Его обычные
и белые consumers получают явную `nonzero_color_or_alpha` policy.
Это сохраняет цвет предыдущих частей после прозрачного перекрытия и
различает покрытый чёрный пиксель от полностью очищенного. Обычный consumer
вычисляет такую маску в своём shader без снимка назначения.

Source binding группового плана подтверждает исходную opacity policy
`128/128/1` по записям игрового владельца. В этом плане части с дополнительным
fade не принимаются: их 16-битное квантование не эквивалентно дробной alpha
обычной RGBA-цели. Source surface author сохраняет собственную цель
`RGBA5551/Z32`, исходные dithering/test policies и нативные consumers.
Прямой HSE не имеет промежуточного квантования и поддерживает затухание частей.

Для группового плана поле actor+130 должно быть нулевым; белый opacity wrapper
требует blend byte 1, а direct HSE — проектируемую ветку `flags[5]`.
Эти ограничения относятся к admission целого плана. Нативные source writers
получают завершённую палитру и sampling policy от владельца изображения.
Сопоставление управляемых shader-входов не заменяет проверку изображения
на аппаратном PS2 или в японском PLAYER.

При alpha 128 источник может обойти scratch surface и вызвать
`0x127A0C → 0x127ABC`. Нативный автор строит `ImageQuad` непосредственно
из HSE: float-координаты, sprite из двух углов или strip из четырёх,
зеркальность actor/part, pivot, UV и целочисленное затухание частей.
Масштабирование этой ветки меняет context matrix и VF20–23 для следующих
слоёв. Нативный план передаёт изменённую матрицу дальше через собственный
cursor; живые записи по-прежнему выполняет исходный код.

Тригонометрия прямых повёрнутых частей вычисляется нативной функцией со
свёрткой диапазона и исходным порядком округления. Она не вызывает guest
CPU и не подставляет host `sin/cos`. Проверка всего ограниченного домена
сопоставляет бинарные значения с исходными retail-функциями.

Неизвестный ресурс, неполная поза, неподдержанное смешивание/окно палитры,
неподтверждённая камера или отказ Vulkan отклоняют группу целиком до cutover.
Проверки материалов находятся у source adapter; backend получает только
явные операции нативного графа.

## Проекция и запись состояния

Три точки direct dispatch и layered author имеют собственные completion
boundaries. Автор передаёт локальные quad/strip meshes и параметры
камеры и позы общему renderer. Для принятой группы GPU выполняет проекцию
и растеризацию этих сеток. Выборки
на разных игровых временах используют одну сетку. `WorldMaterial` сохраняет
унаследованные параметры без повторной записи вершин. Прямые source shapes
содержат собственные color/UV/fog и стиль рисования; фиктивной записи
последней вершины в общее состояние нет.

После yield управление возвращается по исходным guest PC/SP/RA, thread и
сохранённой фазе. Загрузка изображения или палитры, изменение матрицы для
следующего слоя и последующие callbacks остаются у автора. Промежуточный
сброс пакетного курсора отсутствует: публикации уже упорядочены нативной
очередью.
Аутентификация закрепляет полные тела, точки входа и predecessor hooks.
Код и статические таблицы проверяются при холодной активации; запись в их
диапазоны сбрасывает соответствующий proof. Динамические входы проверяются
при использовании. Не переносите сохранённую фазу на другой effect/actor.

Checkpoint сохраняет исходные surface IDs, содержимое целей и выбранную
текстуру. Незавершённый автор продолжает исходную геометрию. Для активного
продолжения из старой записи, где прежний renderer уже принял весь граф,
проверка guest, PC, SP и RA восстанавливает вариант с удалённым writer.

## Воспроизводимые проверки

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_game_source_bindings.py --suite test_instrumentation_composition.py \
  --suite test_instrument_authored_effect.py --suite test_effect_recipe.py \
  --suite test_effect_plain_plan.py --suite test_effect_projected_hse.py \
  --suite test_effect_projection.py --suite test_effect_source_trace.py \
  --suite test_effect_surface_source.py \
  --output "$results"

# С AT1_ELF, AT1_SYSTEM_MENU_GENERATED, AT1_LINUX_VULKAN_ROOT и Vulkan:
python -m pytest -q tests/rendering/effects/test_effect_plain_family_vulkan.py \
  tests/rendering/effects/test_surface_compositor_vulkan.py tests/rendering/effects/test_effect_renderer_vulkan.py \
  tests/rendering/effects/test_effect_wave_family_vulkan.py
```

CPU differential в `tests/rendering/effects/test_effect_recipe.py` исполняет
настоящие исходные dispatcher/helper/projector на управляемых HSE/TIM и
проверяет параметры и порядок. `test_plain_cut_ownership` и
`test_pooled_hse_motion_retail` наблюдают границы source owner и позы.
Статическая composition отдельно проверяет точки замены в закреплённом AOT.

Source→Vulkan witness сравнивает наблюдаемую исходную группу с нативной
по всем RGBA/depth-пикселям: одиночные и слоёные материалы, half/full layout,
обычный и широкий экран. Отрицательные контроли меняют геометрию, порядок,
материал и depth, а отказы выделения должны сохранять прежнюю цель.
Это две группы в общем typed painter; такая сверка не подменяет независимые
пиксельные проверки материалов или сравнение с японским PLAYER.

## Границы проверки

`test_effect_surface_source.py` исполняет полные авторы `0x1799B0`,
`0x179EA0`, `0x17A990`, `0x17ABD8`, исходные clear/restore SDK helpers,
четыре surface leaves и consumers `0x1119F0/0x111F58/0x1122A8`.
Сверяются порядок source callbacks, состояние actor, ABI, геометрия,
sampling policy, подавление треугольников и выбор конкретного ресурса.
Внешний painter mode 36 и текстурный автор mode 37 на этой границе
проверяются по их настоящим source arguments; их внутреннее рисование
покрывают собственные проверки владельцев. Захваченный slot 4 использует
явную аренду `RGBA5551` размером 512×256 или 256×256 и не вызывает
снятые residency callbacks.

Источник идентичности ресурсов и общий порядок описаны в
[контракте renderer](../native-render-ownership.md), исходная поза — в
[контракте передачи позы](ordered-pose-handoff.md).

Перед выпуском требуется обычный Windows PLAYER, проверяемый игровой маршрут
с продолжением, независимый обзор японского сравнения и отдельное измерение
времени кадра по правилам `AGENTS.md`/`PROJECT_DIRECTION.md`. Компонентные
проверки не подтверждают полное покрытие кампании или повышение FPS.
