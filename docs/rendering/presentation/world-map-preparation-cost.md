# Подготовка карты, работа GPU и загрузка переходов

Измерения [PR #362](https://github.com/Xipong/ArTonelico-NativeRemaster/pull/362)
от main `69ccd516a1293fc6306998bf45ecf8a49f4bde1e`. Они проверяют отдельные
участки на одинаковом входе. Это не FPS глобальной карты и не длительность
полного входа в бой, лагерь, космосферу или сохранение.

## Устранённая работа

- Сортировка HiP повторно использует точный EE depth bucket общей вершины.
  Порядок равных глубин, неполные хвосты и EE arithmetic сохранены.
  При нулевом эффективном масштабе все buckets точно равны нулю.
- Immutable HiP section один раз проверяет четыре слова весов всех вершин.
  При побитно одинаковых весах поворот камеры сохраняет normal-prefix plan.
  Смешанные веса сохраняют прежнюю зависимость от порядка. Constant group
  владеет четырьмя словами, освобождая старые vertex views и deferred orders.
- Prepared rigid vertices адресуют уже resident XYZ вместо трёх копий
  координат на каждую выходную вершину: 64 байта вместо 96. Геометрическая
  страница включена в ключ GPU binding и удерживается до завершения чтения.
- Равные quantized GS Z-коды треугольника позволяют уменьшить conservative
  depth bound до `min(origin, 65535) + 32`. Это сохраняет существующее
  доказательство ordinary Model и сужает границу для раннего depth test.
  При разных кодах остаётся прежняя общая граница Z16.
- Paired coverage/signed shader читает текущую глубину до выборки текстуры.
  При `source Z < previous Z` обе исходные alpha-ветки проваливали GEQUAL:
  такой пиксель больше не выполняет выборку и смешивание. Равная глубина
  проходит, а прежнее чтение depth attachment используется повторно.
- Repeat sampling использует существующий immutable сертификат текстуры.
  Постоянный RGBA не требует чтений; постоянный RGB с переменной альфой
  требует одного alpha gather вместо четырёх RGBA fetch. Исходные четыре
  texels, веса интерполяции и округление в байтовом пространстве сохранены.
  При разных RGB остаётся прежняя выборка.
- LZR объединяет соседние группы literal-токенов в проверенный диапазон
  копирования в пределах того же EE бюджета. Регистры, точки вытеснения,
  сериализация продолжения, MMIO и отказы остаются прежними.

Текстуры, палитры, фильтрация, разрешение и игровой темп не изменяются.

## CPU: HiP

Linux, AMD EPYC 9V74, Clang 19, `-O2 -mavx2 -ffp-contract=off`.
Пять чередующихся пар baseline/candidate, 200 измеряемых повторов после
восьми прогревочных. В таблице — медианы пяти процессных медиан активного
CPU-времени текущего потока. Во всех парах контрольные суммы совпали.

| Участок и вход | До, мс | После, мс | Изменение |
|---|---:|---:|---:|
| Ordering: 32 258 треугольников, общие вершины | 1,376 | 1,107 | −19,6% |
| Ordering: раздельные вершины, контроль | 3,978 | 3,725 | −6,4%; заметный разброс |
| Ordering: точный zero-scale случай | 0,885 | 0,024 | −97,3%; узкий специальный случай |
| Prepare + consume: 32 258 треугольников / 1 613 meshes, одинаковые веса | 3,137 | 1,574 | −49,8% |
| Prepare + consume: смешанные веса, контроль | 2,452 | 2,439 | Практически без изменения |

Ordering сравнивает main с `44cb2e99fe`. Normal-prefix сравнивает уже
оптимизированный ordering с `b8fba2cb81`: эти проценты нельзя складывать.
Разовая проверка одинаковых весов занимает 22,34 мкс вместо 1,17 мкс
простого замораживания таблицы. Холодные first-consumption результаты
шумные; ускорение холодного входа по ним не установлено. Доля подходящих
sections в настоящей карте и общий пик RAM здесь не измерялись.

### Повторение

`SRC` — checkout выбранной production-ревизии, `FIXTURE` — checkout этого
PR с одинаковыми probes, `BUILD` — новый каталог вне Git, `ELF` — retail
boot.elf. Соберите отдельно для каждой стороны сравнения.

```bash
mkdir -p "$BUILD"
for at1_probe in hip_order_bench hip_prepare_bench
do
  clang++ -std=c++20 -mavx2 -O2 -ffp-contract=off \
    -I "$SRC/native" -I "$SRC/upstream/runtime/runtime/include" \
    -I "$SRC/upstream/runtime/engine/include" \
    "$FIXTURE/tests/rendering/geometry/$at1_probe.cpp" -o "$BUILD/$at1_probe"
done
"$BUILD/hip_order_bench" 128 200 shared
"$BUILD/hip_order_bench" 128 200 disjoint
"$BUILD/hip_order_bench" 128 200 flat
"$BUILD/hip_prepare_bench" "$ELF" 128 200 uniform
"$BUILD/hip_prepare_bench" "$ELF" 128 200 mixed
```

Повторите пять пар с чередованием очередности baseline/candidate. Сравните
checksum отдельно для каждого режима. Ordering не требует ELF; preparation
проверяет исходные retail codewords model attributes.

## Рендер: компактные вершины и depth bound

Тот же CPU и Clang, программный Vulkan llvmpipe Mesa 25.0.7 / LLVM 19.1.7.
Production source admission → запись → submission → fence, 8 192
текстурированных треугольника, 1 280 × 960. Три чередующиеся пары, 60
измеряемых кадров после 12 прогревочных. Каждый кадр начинает с очистки
RGBA8/R32/D32. Три положения камеры перед замером сравниваются с общим
Model-путём по всем трём плоскостям; проверяются непустое изображение,
фактический prepared draw и все 24 576 выходных вершин.

Только компактный vertex format уменьшил active CPU recording в perspective
сцене с 3,711 до 3,266 мс, при практически неизменном времени Vulkan queue
56,240 → 56,202 мс. В occluded-контроле очередь замедлилась:
54,468 → 56,937 мс (+4,5%). Поэтому сокращение upload само по себе
не объявляется выигрышем raster. Данные upload уменьшились с 2 359 296
до 1 572 864 байт за кадр; общий пик памяти не измерялся.

Сравнение первого этапа с main использует по 180
измеряемых кадров на сторону и режим. Ниже — процентили объединённых
выборок трёх процессов. Время дано в миллисекундах, запись — active CPU.

| Сцена | CPU p50 до → после | CPU p95 до → после | Queue p50 до → после | До fence p50 до → после |
|---|---:|---:|---:|---:|
| Perspective, движение камеры | 3,698 → 3,328 | 5,280 → 4,409 | 55,691 → 55,967 | 59,900 → 59,797 |
| Occluded, ближние поверхности первыми | 6,226 → 5,753 | 13,593 → 11,287 | 56,048 → 54,208 | 63,324 → 60,618 |

Снижение CPU recording повторилось во всех парах: около 10,0% в perspective
и 7,6% в occluded по объединённым p50. Для этих двух правок устойчивый
выигрыш raster на этом драйвере **не подтверждён**. Медианы queue в трёх occluded-парах:
53,990 → 54,223; 62,109 → 53,642; 54,247 → 55,277 мс. Совокупные −3,3%
queue определяет одна медленная baseline-пара. Более тесный flat bound
сохраняет точный результат, но его выгоду на физическом GPU нужно измерять
отдельно. Общий FPS и стоимость настоящей карты из этих цифр не следуют.

### Повторение

Для каждого `SRC` нужен SDK, собранный из его shader/runtime-исходников.
Builder проверяет receipt и сохраняет manifest всех скомпилированных
production owners; объектные файлы от другой ревизии не подмешиваются.
`FIXTURE` — checkout PR. В baseline сначала скопируйте только одинаковую
нагрузку и наблюдатель вызовов. Наблюдатель проверяет stride через
`sizeof(PairedWorldVertex)` и число атрибутов через `sizeof / 16`, поэтому
проверяет обе ABI. Production-исходники baseline при этом не меняются.

```bash
cp "$FIXTURE/tests/rendering/materials/native_rigid_recording_bench.cpp" \
  "$SRC/tests/rendering/materials/native_rigid_recording_bench.cpp"
cp "$FIXTURE/tests/rendering/materials/native_pc_materials_pixels.inc" \
  "$SRC/tests/rendering/materials/native_pc_materials_pixels.inc"
cp "$FIXTURE/tests/rendering/presentation/native_motion_prefix_vulkan.cpp" \
  "$SRC/tests/rendering/presentation/native_motion_prefix_vulkan.cpp"
```

Следующие команды выполните для каждой стороны. Нагрузка и её относительные
fixture includes берутся из того же checkout, что и production headers.
Запускайте один процесс за раз, без параллельной сборки.

```bash
AT1_LINUX_VULKAN_ROOT="$SDK" python3 \
  "$FIXTURE/tests/rendering/presentation/build_native_recording_bench.py" \
  --source-root "$SRC" --fixture-root "$SRC" --compiler clang++ \
  --objects "$BUILD/objects" --output "$BUILD/bin" --workload rigid
AT1_TEST_SOFTWARE_ADAPTER=1 AT1_VK_QUEUE_TIMING=1 \
  "$BUILD/bin/recording-bench" 60 12 128 perspective
AT1_TEST_SOFTWARE_ADAPTER=1 AT1_VK_QUEUE_TIMING=1 \
  "$BUILD/bin/recording-bench" 60 12 128 occluded
```

`record_cpu_us` — активное время потока; `complete_us` — wall-time до fence.
Queue timing сопоставляется по фактическому submission, отдельно от CPU.
Холодная компиляция pipeline и precheck чтения пикселей не входят в тёплый
замер. llvmpipe не предсказывает время физической RX 6800 XT.

## GPU: скрытые фрагменты и repeat sampling

Продолжение сравнивает shader-правки с предыдущей версией PR
`94f33785a88d1591e75e70a1ee122fa50e7122a8`, уже содержащей компактные
вершины и flat bound. Production shader-изменения находятся в коммитах
`1ecd422c7ffa475c6ae650b2142301f000694df5` и
`81e09f4c439c4876d3c07e2764416708fd7831a6`. Эти проценты нельзя складывать
с результатами первого этапа.

Ранний discard опирается на существующий допуск paired route: R32 и D32
содержат одинаковый точный Z16, а сравнение глубины использует GEQUAL.
Прежний shader записывал либо source Z, либо `min(source Z, previous Z)`.
При `source Z < previous Z` обе ветки заведомо проигрывают depth test.
Чтение остаётся упорядоченным относительно предыдущих фрагментов; равные
глубины и обе alpha-ветки сохраняются. Количество FS invocations при этом
может остаться прежним: сокращается работа внутри shader.

Сертификат постоянного RGB/RGBA уже принадлежит immutable decoded view
и проверяется вместе с идентичностью sampled texture. Новых CPU-сканирований
или копий текстуры нет. Alpha gather получает точное пересечение четырёх
уже обёрнутых POT texels, `(wrapped_base + 1) / size`; исходные ST/Q задают
прежние веса. Это одна gather-инструкция вместо четырёх RGBA fetch,
а не обещание четырёхкратного снижения физического VRAM-трафика.

### Нагрузка и измерение

Тот же llvmpipe Mesa 25.0.7 / LLVM 19.1.7 и Clang 19 `-O2`, target
1280 × 960. На каждой стороне 48 meshes, 3072 треугольника, 9216 prepared
vertices и 589824 upload bytes за кадр. Поровну представлены ordinary,
FB_ONLY coverage и signed source-over материалы. Обычная поверхность всегда
имеет mixed-RGB текстуру; только overlay-слои в `shadow*` используют чёрный
RGB с переменной альфой. Indexed текстуры имеют размер 128 × 128 и прежнюю
билинейную repeat-фильтрацию. Это модель допущенных материалов, не извлечённый
retail frame; доля таких материалов в реальной карте здесь не измерялась.

`map` и `shadow` сохраняют perspective-сцену с движением камеры и некоторыми
перекрытиями. `*-occluded` рисует совпадающие слои от ближнего к дальнему.
В `*-visible` каждый следующий слой строго ближе предыдущего: affine camera,
равный Z всех его вершин, `Z = 100 + 64 * mesh_index`. Даже при максимальных
512 meshes глубина остаётся в Z16. Это контроль цены guard без скрытых слоёв.

Для каждого режима выполнены три пары с очередностью baseline/candidate,
candidate/baseline, baseline/candidate: 60 измеряемых кадров после 12
прогревочных. Всего 36 процессов и 2160 измеряемых кадров. Queue timestamps
сопоставлены только с measured submission IDs. Pass/invocation instrumentation
выключена. CPU affinity везде 0-8, `LP_NUM_THREADS` не задан; процессы
исполнялись последовательно без параллельной сборки или других тестов.

Таблица содержит медианы queue внутри каждого процесса, в миллисекундах.
Последняя колонка есть медиана трёх **парных отношений**, а не отношение
двух объединённых выборок.

| Режим | Три baseline-медианы, мс | Три candidate-медианы, мс | Парное изменение queue |
|---|---|---|---:|
| `map` | 30,017; 31,362; 31,295 | 30,209; 30,371; 27,854 | −3,16%; разброс −11,00…+0,64% |
| `map-occluded` | 29,754; 31,214; 30,846 | 24,306; 24,700; 25,206 | **−18,31%**; −20,87…−18,29% |
| `shadow` | 31,038; 31,265; 31,135 | 25,446; 24,616; 28,741 | **−18,02%**; −21,26…−7,69% |
| `shadow-occluded` | 34,099; 32,083; 34,656 | 23,298; 23,239; 24,888 | **−28,19%**; −31,67…−27,57% |
| `map-visible` | 31,797; 31,622; 31,401 | 31,197; 32,157; 31,246 | −0,49%; −1,89…+1,69% |
| `shadow-visible` | 37,084; 32,535; 34,603 | 28,688; 26,307; 29,662 | **−19,14%**; −22,64…−14,28% |

CPU recording контролировался отдельно. Его медианные парные изменения
в том же порядке: −3,11%, +1,06%, −1,73%, −5,39%, −1,45%, −0,71%.
Host production-объекты одинаковы, поэтому отдельного CPU-ускорения от этих
shader-правок не заявляем. В `map` последняя GPU-пара улучшилась на 11,00%
одновременно с CPU на 11,27%; устойчивый выигрыш этого режима не установлен.
`map-visible` практически нейтрален. У трёх shadow-режимов и mixed-occluded
выигрыш очереди повторился во всех трёх парах.

Короткий предварительный контроль `map-visible` с 20 кадрами дал +13,76%
медианного времени queue; CPU менялся в ту же сторону во всех трёх парах.
Его не использовали как окончательный результат: увеличили окно до 60
кадров и отдельно проверили guard, sampler и их сочетание. Большой штраф
в длинном combined-контроле не повторился. При этом у guard есть реальная
цена: в прежнем shader R32 использовался только после ненулевого alpha
failure, а новый запрашивает его до sampling. Это не гарантия ускорения каждого видимого
материала на каждом драйвере. Sampler-only короткий mixed-occluded контроль
также давал +3,78%; итоговая таблица проверяет именно объединённые правки.

### Проверка и повторение

Перед каждым замером три положения камеры сравниваются с общим Model
program 8: RGBA8 и R32 точно, D32 побайтно. Cross-SDK plane hashes также
совпали. Каждый измеряемый кадр подтвердил все три material routes, полную
геометрию, один World pass и отсутствие color/depth feedback copies.
Один pass и отсутствие copies уже были в baseline; это не новое улучшение.

В GPU-сравнении переиспользованы 39 неизменных production/support objects
после проверки SHA-256 всех объектов и dependency closure. Общий benchmark
main пересобран из одной fixture-ревизии для обоих вариантов. SDK source
receipts, hashes библиотек и побайтное равенство SDK headers проверены перед
линковкой. Это изолирует shader-изменения без подмены production-исходников.

Используйте сборку SDK и общего fixture из предыдущего раздела, выбрав
baseline `94f33785a88d1591e75e70a1ee122fa50e7122a8` и текущий PR.
Для каждой стороны и пары выполните:

```bash
for at1_mode in map map-occluded shadow shadow-occluded map-visible shadow-visible
do
  AT1_TEST_SOFTWARE_ADAPTER=1 AT1_VK_QUEUE_TIMING=1 \
    "$BUILD/bin/recording-bench" 60 12 48 "$at1_mode"
done
```

**Допуск на реальном GPU:** обе новые shader-оптимизации требуют
`OrderedColorAttachmentRead`. Нужны ordered rasterization attachment access
и dynamic rendering local read; это независимо от pixel interlock.
Старый launcher-лог RX 6800 XT сообщает Vulkan 1.4 и `pixelInterlock=false`,
но не сообщает первую capability. Поэтому он не доказывает применение
paired/local-read пути на этой карте. При отсутствии допуска runtime
использует прежний generic fallback, который эти две правки не ускоряют.
Аппаратный FPS, полный PLAYER и холодная компиляция pipelines не измерены.

## CPU: распаковка ресурсов

Clang 19 `-O2`, семь чередующихся пар с одинаковой CPU affinity. Это host
wall-time одного потока для 48 распаковок, без чтения архива и GPU.
Количество остановок и итоговые бюджеты совпали.

| Нагрузка | Размер одной распаковки | До, мс | После, мс | Отношение |
|---|---:|---:|---:|---:|
| Literal | 524 288 байт | 328,165 | 10,641 | 30,84× |
| Mixed | 636 928 байт | 338,704 | 17,548 | 19,30× |
| Runs, контроль | 537 600 байт | 13,073 | 13,649 | +4,4% времени |

Контрольный runs-сценарий стал медленнее примерно на 12 мкс за ресурс.
Ускорение literal/mixed не является коэффициентом ускорения всего перехода:
его длительность включает I/O, подготовку сцены и исходные игровые события.

Для повторения подготовьте свежий raw AOT по
[инструкции проверки](../../testing/portable-validation.md), задайте
`AT1_GENERATED` и `AT1_ELF`, затем соберите и запустите существующий
дифференциальный тест. Полученный `native-lzr` поддерживает тот же probe:

```bash
CXX=clang++ python3 -m pytest -q tests/runtime/test_native_lzr.py
"$LZR_BINARY" "$AT1_ELF" --benchmark
```

## Границы проверки

HiP проверен против настоящих raw retail AOT model callers, независимого
ordering oracle и сценариев signed zero, subnormal, насыщения, смешанных
весов, изменения upstream weights и освобождения старого порядка.
ASan/UBSan прошли; LeakSanitizer локально отключён из-за ptrace среды.

LZR differential сравнил 493 сценария CPU/RAM, 65 520 коротких backreference-комбинаций,
431 checkpoint вытеснения, 29 guard-сценариев и routed continuations.

Vulkan-наборы `native-pc-materials`, `native-unlit-triangles` и
`native-map-interlock` прошли с точным сравнением RGBA8/R32/D32. Новые 56
depth-сценариев явно проверяют исполнение prepared route: flat/uncertain,
slopes, wrap, saturation, read-only depth, clip, Z16/16S и Z24/32 fallback.
Проверены rollover геометрических страниц, исходный W, отличный от единицы,
texture/address/material modes и lifetime удерживаемой поверхности.
Финальный полный `native-pc-materials` использовал тестовый main с `-O0`
и production-объекты с `-O2`. Benchmark целиком собран с `-O2`.

После объединения GPU shader-правок повторно прошли все три Vulkan-набора.
Дополнительные 144 сравнения покрывают repeat extents `4×4`, `1×16`, `16×1`,
смену палитры с отзывом и восстановлением uniform-сертификата, wrap seams,
отрицательные и большие конечные ST, переменный Q и дробную альфу.
Проверены paired coverage/signed и непарные local-read маршруты, включая побайтный D32.
Все 24 RGBA8/R32/D32 digest-строки unlit-набора совпали с его каноническим
reference companion. Loader trace подтвердил загрузку именно combined SDK.

Полный PLAYER-маршрут не запускался: в среде нет установленных ресурсов/RPK.
Для проверки на RX 6800 XT используйте
[одинаковый маршрут Виола → карта → Карулу](viola-map-render-cost.md)
и одинаковую исходную карту памяти. Старый launcher-лог с рассинхроном
использовался только для поиска затрат, а не как baseline текущего main.
