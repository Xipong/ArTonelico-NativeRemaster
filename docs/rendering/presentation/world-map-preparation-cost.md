# Подготовка карты и загрузка переходов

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
  доказательство ordinary Model и даёт раннее отсечение скрытых пикселей.
  При разных кодах остаётся прежняя общая граница Z16.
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

## Рендер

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

Финальное сравнение main с обеими render-правками использует по 180
измеряемых кадров на сторону и режим. Ниже — процентили объединённых
выборок трёх процессов. Время дано в миллисекундах, запись — active CPU.

| Сцена | CPU p50 до → после | CPU p95 до → после | Queue p50 до → после | До fence p50 до → после |
|---|---:|---:|---:|---:|
| Perspective, движение камеры | 3,698 → 3,328 | 5,280 → 4,409 | 55,691 → 55,967 | 59,900 → 59,797 |
| Occluded, ближние поверхности первыми | 6,226 → 5,753 | 13,593 → 11,287 | 56,048 → 54,208 | 63,324 → 60,618 |

Снижение CPU recording повторилось во всех парах: около 10,0% в perspective
и 7,6% в occluded по объединённым p50. Устойчивый выигрыш raster на этом
драйвере **не подтверждён**. Медианы queue в трёх occluded-парах:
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

Полный PLAYER-маршрут не запускался: в среде нет установленных ресурсов/RPK.
Для проверки на RX 6800 XT используйте
[одинаковый маршрут Виола → карта → Карулу](viola-map-render-cost.md)
и одинаковую исходную карту памяти. Старый launcher-лог с рассинхроном
использовался только для поиска затрат, а не как baseline текущего main.
