# Нативные одиночные и слоёные HSE-эффекты

Штатный профиль `effect-families` передаёт одиночные **0/6/7** и слоёные
**1/2/8/9/10 при unsigned subtype ≥2/11/13–16/33–35** нативному автору
до первой GIF-записи перенесённого автора. Dispatcher setup/bracket
продолжает исполняться. `effect_plain_recipe.hpp` получает собственные
значения effect/actor, исходную HSE-позу, аренды TIM и матрицу камеры.
Результат — обычный `effect_author::Group`: поколения поверхностей,
геометрия, материалы и порядок проходов. WGPU renderer не получает mode ID.

Это удаляет исходную растеризацию принятой группы. Весь GS-путь игры
пока не удалён: неподдержанные состояния и другие производители остаются
у исходных владельцев. Нативный scanout сам по себе не доказывает отсутствие
GS-растеризации, VRAM-зависимостей или обратного чтения.

## Владельцы и сохранённая семантика

| Ответственность | Владелец |
| --- | --- |
| Классификация семейств | `engine/include/at1/effect_modes.hpp` |
| План слоёв и surface consumers | `engine/include/at1/effect_plain_recipe.hpp` |
| Прямая float-геометрия HSE | `engine/include/at1/effect_hse_projected.hpp` |
| Точная тригонометрия ограниченного HSE-домена | `engine/include/at1/effect_trig.hpp` |
| Исходные камеры и проекция | `engine/effect_projection.cpp` |
| Snapshot ресурсов и проверка источника вызова | `runtime/include/at1_effect_recipe_binding.hpp` |
| Приём целой группы реальным render owner | `runtime/src/gs/authored_effect_ingress.cpp` |
| Отключение заменённых raster kicks и продолжения | `runtime/include/at1_effect_graph_cut.hpp` |
| Аутентификация AOT и постановка hooks | `tools/instrument_authored_effect_units.py` |

Все пути таблицы находятся внутри `upstream/runtime`, кроме `tools`.
Исходные setup/update handlers, публикация alpha в effect, изменения
живого actor, ссылки на текстуры, allocator и регистровые записи остаются
в исходном исполнении. Нативный план не выполняет их второй раз.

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
включая `A>128`. Перед каждым quad он получает снимок его назначения,
чтобы пересечение последующих слоёв читало актуальный результат.
Снимки принадлежат renderer, повторно используются в пределах бюджета;
копируется ограниченная область quad с учётом scissor и широкой апертуры.

Scratch producer использует `source_over_replace_alpha`: RGB смешивается,
а alpha заменяется последней частью, в том числе прозрачной. Его обычные
и белые consumers получают явную `nonzero_color_or_alpha` policy.
Это сохраняет цвет предыдущих частей после прозрачного перекрытия и
различает покрытый чёрный пиксель от полностью очищенного. Обычный consumer
вычисляет такую маску в своём shader без снимка назначения.

Source binding подтверждает исходную opacity policy `128/128/1` по записям
игрового владельца, а не по декодированным GS-регистрам. Для новых scratch
поверхностей части с дополнительным fade пока отклоняются: их CT16-квантование
не эквивалентно дробной alpha обычной RGBA-цели. Прямой HSE не имеет этого
промежуточного преобразования и поддерживает затухание частей.

Поле actor+130 (TEXCLUT.COV) должно быть нулевым; белый TEXA wrapper
требует blend byte 1, а direct HSE — проектируемую ветку `flags[5]`.
Маска соответствует текущему заменяемому GS shader; его отсутствие
DTHE/DIMX также остаётся ограничением сравнения с аппаратным PS2.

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
неподтверждённая камера или отказ WGPU отклоняют группу целиком до cutover.
Проверки материалов находятся у source adapter; backend получает только
явные операции нативного графа.

## Удаление заменённого GS-рисования

Три точки direct dispatch и layered author имеют собственные completion
boundaries. Внутри принятого вызова меняется только дескриптор raster kick:
`XYZ2/XYZF2` становится `XYZ3/XYZF3`. Исходный код по-прежнему записывает
пакет, двигает указатель, выставляет материал и обновляет assembler.
Поэтому следующие производители получают прежнее унаследованное состояние.

После yield полномочия восстанавливаются по идентичности CPU, guest thread,
layout epoch, SP/RA и сохранённым frame владельца. У одиночного автора нет
compound frame; layered сохраняет frame на 1376 байт. Прямой projected HSE
дополнительно проверяет wrapper 80 байт и leaf 352 байта. Соседний world/HUD
потребитель общего HSE writer не получает право отключить свою отрисовку.

Аутентифицируются dispatcher, исходные plain/layered helpers, целиком
projected-HSE author по обе стороны границы AOT units и его projector.
Отдельно связываются исходные arithmetic helpers и sin/cos kernels.
Известные predecessor hooks сохраняются; изменение исходного тела или
повторное применение transform отклоняется до публикации generated output.

## Воспроизводимые проверки

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_game_source_bindings.py --suite test_instrumentation_composition.py \
  --suite test_instrument_authored_effect.py --suite test_effect_recipe.py \
  --suite test_effect_plain_plan.py --suite test_effect_projected_hse.py \
  --suite test_effect_projection.py --suite test_effect_source_trace.py \
  --output /tmp/at1-native-effects

# С AT1_ELF, AT1_SYSTEM_MENU_GENERATED, AT1_LINUX_WGPU_ROOT и Vulkan:
python -m pytest -q tests/test_effect_plain_family_wgpu.py \
  tests/test_surface_compositor_wgpu.py tests/test_effect_renderer_wgpu.py \
  tests/test_effect_wave_family_wgpu.py
```

CPU differential исполняет настоящий dispatcher/helpers/projector на
контролируемых HSE/TIM, проверяет план, геометрию и записи в actor/effect.
Continuation witness сравнивает все регистры CPU/FPU/VU, budget, память
вне выходных пакетов, allocator и синхронные/возобновлённые результаты.
Production GIF/GS parser отдельно подтверждает ноль старых draw/clear при
сохранении остальных записей. Отказ stage даёт прежние байты пакета.

Source→Vulkan witness сравнивает наблюдаемую исходную группу с нативной
по всем RGBA/depth-пикселям: одиночные и слоёные материалы, half/full layout,
обычный и широкий экран. Отрицательные контроли меняют геометрию, порядок,
материал и depth, а отказы выделения должны сохранять прежнюю цель.
Это две группы в общем typed painter; такая сверка не подменяет независимые
пиксельные проверки материалов или сравнение с японским PLAYER.

## Что ещё требуется для удаления GS целиком

| Оставшаяся зависимость | Почему её нельзя удалить вместе с этими effects |
| --- | --- |
| Modes 36/37 | Внешний painter и offset surface имеют других авторов и потребителей |
| HiP/VIF модели | Native model ingress ещё выполняет shadow comparison; подавление исходной геометрии не подтверждено |
| Общие scene/world/HUD producers | Native scene batches могут сосуществовать с canonical raster; source-native эффект не заменяет их |
| Текстуры, палитры и поверхности | Часть материалов всё ещё читает GS VRAM/CLUT, а поддержанный native TIM-путь не покрывает все форматы |
| Readback и переходы | Возврат изображения в EE RAM и его последующие читатели требуют нативного владельца данных |
| FINISH/SIGNAL/CSR/IMR/BUSDIR | События и порядок исполнения влияют на симуляцию; их нельзя превратить в пустые функции |
| Сохранения | Существующий state сохраняет GS-состояние/VRAM/CLUT; удаление требует совместимой миграции |

Перед выпуском требуется обычный Windows PLAYER, проверяемый игровой маршрут
с продолжением, независимый обзор японского сравнения и отдельное измерение
времени кадра по правилам `AGENTS.md`/`PROJECT_DIRECTION.md`. Компонентные
проверки не подтверждают полное покрытие кампании или повышение FPS.
