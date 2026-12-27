# Нативная сцена: подготовка по потребителю

Наблюдаемое поведение игры задаёт контракт: изображение, игровое время, порядок событий, ввод и lifetime до последнего GPU-читателя. Публикация исходного состояния, проверка повторного использования и исполнение изображения могут иметь разных владельцев и представления данных. [Цели продукта](../../../PROJECT_DIRECTION.md) · [Владельцы](../native-render-ownership.md) · [Тайминг](../presentation/presentation-timing.md)

## Границы работы

| Граница | Контракт и устранённая работа |
|---|---|
| Публикация World | Сохраняет выбранные vertices, normal plan, pixels, replacement, параметры модели и CPU-слова материала. Публикация сама по себе не размещает эти данные в GPU |
| Эффекты | Готовая запись владеет исходной группой. Только исполнитель сцены открывает проход для World и эффектов. Отдельная команда чтения в очереди видит цвет и глубину всех предыдущих записей. Это проверяет сценарий `native-pc-depth-domain` |
| Проверка материала | `TextureDecoder::prepare` предоставляет opacity и decoded metadata. Доказательство видимости или reuse не требует sampled image |
| Допуск растрового потребителя | `WorldCoverage` проверяет точную область записи до размещения геометрии, параметров, setup и изображения. Prepared replay заново проверяет исходный scissor на выбранной камере |
| Геометрия и нормали | CPU-признаки меша доступны для отсечения. Первый реальный raster/UV reader упаковывает нужные диапазоны; UV reader не создаёт индексный поток. Normal prefix выбирается из geometry конкретного источника даже при общей базовой геометрии |
| Параметры модели | Равные исходные значения делят `WorldProgram`. Первый растровый читатель размещает его 640 байт один раз. Временные sampled/UV значения остаются у encoder |
| Отмена записи | Общий ресурс удерживает собственную инициализацию через `UploadReceipt`. Следующий потребитель может использовать её после отмены первого кадра, без повторной загрузки и без исполнения других отменённых кадров |
| Константная текстура | Сертифицированная программа repeat-modulate с постоянными RGBA получает texel из setup. Ей не нужна загрузка изображения. Другая программа может позже материализовать те же сохранённые pixels |
| Численная выборка | Проверка reuse, проверка префикса и запись World используют один результат в пределах выбранного изображения. Прямой проход без проверок сохраняет прежний временный scratch |
| Интерфейс шейдера | Равные descriptor/pipeline layouts одного устройства имеют один native объект независимо от подсистемы, которая их запросила |
| Зависимость Vulkan | Независимая явная операция сохраняет предыдущий доступ к другому ресурсу. Следующий потребитель получает прямой переход; финальная граница восстанавливает стабильные scopes/layouts |

Это не отменяет обязательное декодирование для opacity, загрузку действительно читаемой текстуры или исходные операции с наблюдаемым результатом. Выбранный HD replacement переживает смену текущего replacement и удаление исходного автора. Уже записанный GPU reader удерживает собственные ресурсы до завершения submission.

### От видимости к размещению

Пустая область непрозрачных texels позволяет пропустить draw только при доказанном отсутствии наблюдаемой записи. В частности, нулевая alpha при source-over может всё ещё менять alpha целевого CT32. Проверка сохраняет этот draw, если канал не замаскирован; CT24 и CT32 с маской alpha допускают отсечение. Материальные gates, порядок примитивов и запись глубины остаются частью решения.

Исходный pose больше не содержит адресов ещё не размещённой геометрии. `bind_world_geometry` подставляет смещения в отдельную копию перед GPU upload. Смена меша или normal prefix отзывает старый GPU uniform, даже если численная поза совпала. Поле, которое содержит постоянный Qmap RGBA либо смещение clipped polygon, сохраняет своё значение.

`WorldGeometryReads` собирает зависимости одного encoder. Все новые меши в одном неопубликованном диапазоне страницы разделяют загрузку этого диапазона при завершении записи. Page rollover завершает предыдущий диапазон. Таким образом, перенос размещения к читателю не создаёт отдельный upload на каждый draw. Неотправленный encoder не объявляет загрузку выполненной.

## Границы повторного использования

[VisualScene::Sample](../../../upstream/runtime/core/engine/include/at1/visual_scene.hpp) принадлежит одному решению о выводе. [OwnedScene::Execution](../../../upstream/runtime/runtime/src/render/gpu/scene/visual_sampling.cpp) владеет ленивой выборкой World, модельных констант и эффектов. Пробы reuse и запись читают одно наблюдение. Новое решение, даже на том же игровом времени, не наследует численные значения прошлого. Физическая и визуальная выборки сохраняют собственную семантику.

При запросе удержания Execution сохраняет результат по индексу действия и observation; иначе использует временную строку. Модельные константы вычисляются у потребителя и переиспользуются в пределах того же удержанного значения. При уничтожении Execution освобождает заимствованные указатели и sampled palettes; повторно используемая память не является повторно используемой выборкой.

Общие Vulkan-интерфейсы используют точный ABI ключ, включая shader visibility, позиции descriptor sets, push constants и flags. Cache держит weak references. Он не продлевает жизнь интерфейса после последнего клиента и не сериализует создание разных ключей под общей блокировкой. [Полный контракт интерфейсов, зависимостей и retirement](native-resource-lifetimes.md)

## Измерения на одинаковом вводе

[Исторические измерения и пиксельные проверки](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/cf2dbaf230baffb4a1664f6286781c6a0fc1c05d/docs/rendering/scene/native-scene-lifecycle.md#измерения-на-одинаковом-вводе) относятся к указанным ревизиям после #371. Актуальная проверка использует текущие входы и owners; software Vulkan не доказывает аппаратную скорость или задержку перехода в бой.

## Воспроизведение

Для CPU A/B нужен checkout базы и собранный Vulkan SDK. Пути ниже задаёт окружение запуска:

```sh
python tests/rendering/presentation/compare_visual_observation.py \
  "$BASELINE" "$CANDIDATE" --sdk "$AT1_LINUX_VULKAN_ROOT" \
  --output "$RESULTS/visual-observation"

python tests/rendering/geometry/run_world_geometry_admission_benchmark.py \
  --base-ref "$BASELINE" --out "$RESULTS/world-geometry-admission.json"
```

Счётчик интерфейсов использует публичный ABI и одинаковую программу с двумя SDK. На Linux соберите fixture один раз, затем выполните с библиотекой базы и кандидата через `LD_LIBRARY_PATH`:

```sh
clang++ -std=c++20 -O2 -pthread \
  -I "$AT1_LINUX_VULKAN_ROOT/include" \
  tests/rendering/source_memory/binding_interface_bench.cpp \
  -L "$AT1_LINUX_VULKAN_ROOT/lib" -lat1_vulkan \
  -o "$RESULTS/binding-interface-bench"
AT1_VK_VALIDATION=0 LD_LIBRARY_PATH="$BASELINE_SDK/lib:$LD_LIBRARY_PATH" \
  "$RESULTS/binding-interface-bench"
AT1_VK_VALIDATION=0 LD_LIBRARY_PATH="$AT1_LINUX_VULKAN_ROOT/lib:$LD_LIBRARY_PATH" \
  "$RESULTS/binding-interface-bench"
```

Vulkan fixture считает реальные barriers только в тестовой сборке. Для A/B выполните один и тот же `commands/packet/tests.rs` с реализацией каждой стороны:

```sh
AT1_TEST_SOFTWARE_ADAPTER=1 AT1_VK_VALIDATION=1 AT1_VK_PASS_TIMING=1 \
  cargo test --manifest-path upstream/runtime/core/engine/vulkan/Cargo.toml \
  --features shader-fixtures --locked \
  interleaved_transfers_preserve_pixels_subresources_and_cancelled_recorders \
  -- --include-ignored --nocapture --test-threads=1
```

Полный набор Rust-проверок без WSI использует `-- --include-ignored --skip wsi:: --test-threads=1`. Изменённые GPU image/setup lifetimes проверяет `native-pc-transitions` в `run_native_motion_prefix_vulkan.py`, включая независимый RGBA/depth oracle, скрытый draw, позднее первое использование ресурса и смену HD publication. `native-pc-translation` проверяет retirement графических программ. Численные границы времени и авторские кривые проверяют `test_visual_state.py` и `test_continuous_animation.py`.

Продолжение жизненного цикла проверяют `native-world-program-admission`, `native-world-coverage-admission` и `native-world-geometry-admission` в том же runner. Счётчики перехватывают реальные Vulkan allocations, host flushes, transfers и создание bindings/pipelines. Пиксельный oracle проверяет source и retained consumers, CT24/CT32, смену камеры, старые выбранные ресурсы и отменённые записи. Эти случаи включены в полную и сокращённую GPU-проверку CI.

Для аппаратной оценки нужен A/B одного маршрута PLAYER с теми же данными, настройками, вводом и интерполяцией. Сопоставляются CPU/GPU intervals, новые изображения, p50/p95/p99 и обе стороны переходов по [контракту тайминга](../presentation/presentation-timing.md#что-измерять-отдельно). Software Vulkan и возврат Present не заменяют эти измерения.
