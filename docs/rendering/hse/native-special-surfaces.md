# Нативные surface authors 36 и 37

Оставшиеся два render family реестра `effect+20` подключены к штатному
`effect-families` через собственные source adapters. Автор выбирается до
первой заменяемой GIF-записи. Общий WGPU renderer получает только поверхности,
изображения, геометрию, материалы и порядок; mode IDs в него не передаются.

| Семейство | Исходный владелец | Нативный результат |
| --- | --- | --- |
| 36 | `17F264 → 17F084 → 17A990 → 306630` | Внутренний HSE, radial triangle fans в сцене, затем consumer внешнего очищенного scratch |
| 37 | `17F254 → 17F050 → 179EA0` | HSE в scratch, scrolling TIM поверх destination-alpha mask, consumer готовой поверхности |

## Radial painter 36

`effect_external_recipe.hpp` читает снимок effect/actor, preset из игрового
владельца и его массив точек. Штатная установка mode 36 создаёт preset 1 с
200 точками. Binding подтверждает именно этот preset, source queue и
descriptor; другой вызов общего `306630` не получает полномочий отключать
свою геометрию.

Исходные update/free и шаги alpha/distance продолжают исполняться один раз
в исходном порядке. Нативный автор вычисляет значения для следующего draw
из того же начального снимка. Он не повторяет живые записи. Два restore
draw environment возвращают **cached scene**, а не родительскую временную
поверхность: внутренний HSE рисуется в RGB5A1 scratch, fan — непосредственно
в сцене. Внешний scratch остаётся очищенным. Его финальный consumer всё
равно нужен, поскольку прозрачная текстура может заменить alpha назначения.

Fan использует явный `SurfaceMesh`, repeat UV, исходный sampler, per-vertex
geometry и additive/source-over с заменой alpha. DATE берётся из исходных
типизированных полей владельца. TEST fan всегда пропускает глубину и не
записывает её; последующий scene consumer сохраняет отдельную проверку
глубины cached draw environment. При разбиении после 360 вершин следующий
center XYZ берётся из завершившей предыдущий участок точки, хотя его UV
остаётся центральным: это исходная семантика, а не новый triangulation.

## Scrolling mask 37

`effect_offset_recipe.hpp` всегда создаёт scratch при ненулевой alpha.
Здесь нет plain shortcut на alpha 128 и нет условия middle по `flags[10]`.
HSE-поза рисуется первой, затем TIM из `effect+88` накладывается только там,
где producer установил старший бит alpha. Выбираются живые смещения
`effect+92/+96`; update handler остаётся исходным владельцем их продвижения.

Каждый из двух UV endpoints маскируется 14 битами самостоятельно. Свести
начальное смещение по модулю atlas недостаточно: при переполнении второго
конца меняется наклон интерполяции. TIM и HSE используют repeat, nearest или
linear из source sampler/bracket. Совпавший ordinal HSE и overlay не меняет
роль ресурса и не создаёт ошибку кэша.

Поддержанный overlay TEST selector — 0: DATE/DATM=1, depth always, без записи
Z. Прочие source TEST selectors пока отклоняются целой группой. В конце
восстанавливаются source context и обычная scene depth policy.

## Общие материалы и потребители

Промежуточные поверхности имеют явную `rgb5a1` encoding. Каждый write
квантует RGB и заменяет alpha, включая нулевую. Это позволяет принимать
затухающие и пересекающиеся HSE parts. Фильтрация RGB и alpha выполняется
раздельно, с округлением исходных RGB255/alpha128 перед modulation.
Для surface consumers nonzero mask выводится по каждому texel до фильтрации.

Scene encoding берётся из game-authored queue+60: RGB24 сохраняет alpha,
RGBA32 хранит исходный alpha byte, RGB16/RGB16S сохраняют RGB5A1. Ни один из
этих вводов не реконструируется из GS primitive или packet decoder.
Projected consumers используют исходную camera matrix. Screen consumers
имеют отдельную арифметику `17B454` и проверенные source depth constants;
геометрия одного пути не подставляется в другой.

## Отключение исходных raster kicks

Native group сначала принимает реальный render owner. Только после этого
`at1_effect_graph_cut` разрешает замену kick descriptors на no-kick variant.
Проверяется полная ancestry: wrapper, helper, внешний painter/overlay,
guest thread, CPU и source/layout epoch. После yield восстанавливается
тот же владелец. Другие callers общих HSE/clear/sprite writers остаются
за пределами полномочий.

Сохраняются исходные packet lengths, очереди, allocator/resource lifetime,
CPU/FPU/VU side effects и регистровые записи. После отказа stage исполняется
исходный поток. Это перенос владельца отрисовки с фактическим отключением
его старых draws, а не удаление всех транспортных и событийных функций GS.

## Проверки и границы результата

`test_effect_external_recipe.py` и `test_effect_offset_recipe.py` исполняют
аутентифицированные retail dispatcher/helpers на контролируемых ресурсах.
Они проверяют native geometry/material inputs, source writes, продолжение,
refusal и ноль прежних raster kicks через настоящий GIF/GS parser.
Для mode 36 проверены 163 source cases, 34 214 fan vertices, 16 цепочек
retirement и 48 настоящих resumes. В actual GIF/GS parser число старых
kicks меняется с 206 на 0 для active branch и с 2 на 0 при expiry.
Vulkan witness проверяет 26 исходных цепочек, 5 200 fan triangles и
7 454 720 RGBA-пикселей сцены без расхождений цвета/глубины.

Vulkan cases сравниваются с независимой арифметикой исходных primitive
на native sample centers; изменённые order/UV/filter/mask/depth служат
отрицательными контролями. Для mode 37 проверены 2 304 source cases,
включая 576 веток с нулевой alpha, и 24 полных цепочки retirement с
синхронным выполнением, yield и отказом admission. GPU-проверка охватывает
240 случаев и 84 541 440 RGBA-пикселей промежуточной поверхности и итоговой
сцены; сравнение цвета и глубины не выявило расхождений.

Fan UV и coverage получает отдельный минимальный WGPU rasterizer из
координат настоящего исходного GS primitive. Он не использует native
recipe, `EffectRenderer` или геометрию кандидата. Исходные textures,
filtering, material, DATE и порядок writes вычисляются независимым scalar
эталоном. Это исключает ложные расхождения от CPU double interpolation
на границе округления texel, сохраняя строгое побайтовое сравнение RGBA.
Геометрия XY/UV отдельно сравнивается с authenticated source vertices.
Такой эталон не объявляет совпадение разных конвенций raster coverage
аппаратного PS2 и WGPU.

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_effect_external_recipe.py --suite test_effect_offset_recipe.py \
  --suite test_instrument_authored_effect.py --output /tmp/at1-special-effects

# AT1_ELF, AT1_SYSTEM_MENU_GENERATED, AT1_LINUX_WGPU_ROOT и Vulkan:
python -m pytest -q tests/test_effect_external_recipe.py::test_external_recipe_retail_vulkan \
  tests/test_effect_offset_recipe.py::test_offset_recipe_retail_vulkan \
  tests/test_surface_compositor_wgpu.py
```

Недоступные ресурсы, неподтверждённые source состояния или отказ render
admission сохраняют исходный путь. Компонентная проверка не устанавливает
частоту встречаемости этих режимов в кампании, отсутствие всех GS readers,
качество кадра обычного Windows PLAYER или изменение FPS. Условия живой
приёмки из `AGENTS.md`/`PROJECT_DIRECTION.md` остаются обязательными.
