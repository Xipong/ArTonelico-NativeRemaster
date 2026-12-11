# Нативная сцена: подготовка по потребителю

Наблюдаемое поведение игры задаёт контракт: изображение, игровое время, порядок событий, ввод и lifetime до последнего GPU-читателя. Публикация исходного состояния, проверка повторного использования и исполнение изображения могут иметь разных владельцев и представления данных. [Цели продукта](../../../PROJECT_DIRECTION.md) · [Владельцы](../native-render-ownership.md) · [Тайминг](../presentation/presentation-timing.md)

## Границы работы

| Граница | Контракт и устранённая работа |
|---|---|
| Публикация World | Сохраняет выбранные immutable pixels, replacement и CPU-слова материала. Публикация материала сама по себе больше не загружает setup и HD image в GPU |
| Проверка материала | `TextureDecoder::prepare` предоставляет opacity и decoded metadata. Доказательство видимости или reuse не требует sampled image |
| Допуск растрового потребителя | `record_world_instance` создаёт нужный setup и вызывает `TextureDecoder::image` перед привязкой ресурсов. Ранний отказ от draw не создаёт этих ресурсов. Поздняя проверка Qmap coverage всё ещё может отклонить draw после подготовки |
| Константная текстура | Сертифицированная программа repeat-modulate с постоянными RGBA получает texel из setup. Ей не нужна загрузка изображения. Другая программа может позже материализовать те же сохранённые pixels |
| Численная выборка | Проверка reuse, проверка префикса и запись World используют один результат в пределах выбранного изображения. Прямой проход без проверок сохраняет прежний временный scratch |
| Интерфейс шейдера | Равные descriptor/pipeline layouts одного устройства имеют один native объект независимо от подсистемы, которая их запросила |
| Зависимость Vulkan | Независимая явная операция сохраняет предыдущий доступ к другому ресурсу. Следующий потребитель получает прямой переход; финальная граница восстанавливает стабильные scopes/layouts |

Это не отменяет обязательное декодирование для opacity, загрузку действительно читаемой текстуры или исходные операции с наблюдаемым результатом. Выбранный HD replacement переживает смену текущего replacement и удаление исходного автора. Уже записанный GPU reader удерживает собственные ресурсы до завершения submission.

## Границы повторного использования

`WorldObservation` относится к отдельному изображению. Ключ содержит observation ID, время, автора объекта, размещение и камеру. Каждый новый `SceneSampler::begin` меняет ID, включая вывод на том же игровом времени. Перепубликация экземпляра сбрасывает сохранённый результат. Физический и визуальный пути имеют разные preparation objects.

Сохранение включается только по запросу доказательства reuse или префикса. Растровая запись читает готовую выборку, если она есть. Иначе она использует временное хранилище, без дополнительного выделения на каждый объект. Модельные константы можно сохранить с той же выборкой; упорядоченные UV вычисляются у потребителя. Анимированный skin оставлен существующему сэмплеру палитр: дополнительный shared owner между изображениями мешал бы повторному использованию его памяти.

Общие Vulkan-интерфейсы используют точный ABI ключ, включая shader visibility, позиции descriptor sets, push constants и flags. Cache держит weak references. Он не продлевает жизнь интерфейса после последнего клиента и не сериализует создание разных ключей под общей блокировкой. [Полный контракт интерфейсов, зависимостей и retirement](native-resource-lifetimes.md)

## Измерения на одинаковом вводе

База сравнения: `ac5eaaa8`, актуальный `main` после PR #371. Среда: Linux, Clang/LLVM 19, software Vulkan Mesa 25.0.7. Проверки Vulkan включают validation и readback; CPU timing проводится отдельно без validation. Эти данные характеризуют конкретную устранённую работу и CPU fixtures. Аппаратные GPU frame time, FPS игры и задержка входа в бой здесь не измерялись.

### Интерфейсы и зависимости

| Одинаковый workload | main | Изменение |
|---|---:|---:|
| 128 одновременно живых равных descriptor layout requests | 128 native объектов | 1 |
| 128 одновременно живых равных pipeline layout requests | 128 native объектов | 1 |
| Живые layouts после удаления всех клиентов | 0 | 0 |
| Image barrier records в interleaved transfer fixture | 19 | 15 |
| Buffer barrier records в том же fixture | 12 | 11 |
| Вызовы `vkCmdPipelineBarrier2` в том же fixture | 14 | 14 |

Layout workload меняет порядок входных bindings, сохраняет все 128 клиентов до подсчёта и повторяет создание/retirement 17 раз, включая прогрев. Barrier workload включает перемежающиеся независимые buffers/images, отменённый recorder и частичные слои image. Таблица считает фактические вызовы драйвера deferred recorder до завершения его `Finish`. Независимый byte oracle выполняется в immediate и deferred режимах и дополнительно проверяет чтение следующим command list. Readback байтов и пикселей совпал. Сократилось число resource barriers внутри вызовов, а не число API-вызовов.

### Численная выборка World

`compare_visual_observation.py` собирает настоящий `visual_sampling.cpp` из обоих деревьев с одной fixture. На каждом изображении выбираются 2048 объектов; 12 прогревочных и 120 измеренных изображений, пять чередующихся пар A/B. Таблица показывает медиану thread CPU time на изображение, 600 значений на сторону.

| Обходы одного изображения | main, мкс | Изменение, мкс | Отношение main / изменение |
|---|---:|---:|---:|
| Один прямой обход | 482,91 | 483,11 | 1,00 |
| Проверка и повторный обход | 1394,28 | 866,42 | 1,61 |
| Проверка и два повторных обхода | 1613,99 | 843,78 | 1,91 |

Бенчмарк проверяет побитовый digest выбранных изменяющихся каналов: поворот и перенос модели, anchor, поворот частицы и fog. Digest совпал между деревьями для каждого workload. Это CPU workload численной выборки, не полное время кадра. Средние значения и хвосты зависят от фоновой нагрузки общей машины; таблица не даёт обещания аналогичного ускорения игры.

### Проверки поведения и lifetime

| Проверка | Результат |
|---|---|
| Скрытый stock/HD draw, CT24 и CT32 | Ноль sampled image allocations/uploads и отсутствие material setup range; независимый RGBA/depth oracle совпал |
| Позднее видимое использование того же ресурса | Единственная загрузка 16 байт stock или 64 байт HD; сохранённое изображение и глубина совпали с oracle |
| Постоянный RGBA в repeat program | Ноль байт image upload; переход к общей программе загрузил 16 байт один раз и сохранил пиксели |
| Две отложенные HD-публикации | После смены replacement и retirement автора сначала записана новая, затем старая сцена; каждая прочитала собственные pixels |
| Rust Vulkan | 26 проверок пройдено с validation; три WSI-проверки исключены из-за отсутствия дисплея |
| Texture cache | 13 проверок пройдено |
| Численная выборка и анимация | Два pytest-теста пройдено, включая 9196 проверок авторской анимации; visual state также прошёл UBSan |
| GPU-сцена | Пройдены `native-pc-transitions`, `native-pc-materials`, `native-pc-atlas-coverage`, `native-pc-translation`, `visual-scene-reuse`, `world-persistent-source`, `world-uv-endpoints` |
| Vulkan resource/compute order | Пройдены readback, отмена записей, upload retirement и три режима зависимых compute dispatches |

Проверка shutdown обнаружила существовавшее и на базе отсутствие release у `world_feedback_gather_stock`. Добавлен release рядом с остальными графическими программами. После shutdown остаётся ноль scene textures, views, descriptor sets, descriptor layouts, render/compute pipelines, pipeline layouts и shaders; повторная инициализация сохраняет пиксели актёра. Допустимые device-owned upload storage и command pools живут до освобождения самого устройства.

## Воспроизведение

Для CPU A/B нужен checkout базы и собранный Vulkan SDK. Пути ниже задаёт окружение запуска:

```sh
python tests/rendering/presentation/compare_visual_observation.py \
  "$BASELINE" "$CANDIDATE" --sdk "$AT1_LINUX_VULKAN_ROOT" \
  --output "$RESULTS/visual-observation"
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
  cargo test --manifest-path upstream/runtime/engine/vulkan/Cargo.toml \
  --features shader-fixtures --locked \
  interleaved_transfers_preserve_pixels_subresources_and_cancelled_recorders \
  -- --include-ignored --nocapture --test-threads=1
```

Полный набор Rust-проверок без WSI использует `-- --include-ignored --skip wsi:: --test-threads=1`. Изменённые GPU image/setup lifetimes проверяет `native-pc-transitions` в `run_native_motion_prefix_vulkan.py`, включая независимый RGBA/depth oracle, скрытый draw, позднее первое использование ресурса и смену HD publication. `native-pc-translation` проверяет retirement графических программ. Численные границы времени и авторские кривые проверяют `test_visual_state.py` и `test_continuous_animation.py`.

Для аппаратной оценки нужен A/B одного маршрута PLAYER с теми же данными, настройками, вводом и интерполяцией. Сопоставляются CPU/GPU intervals, новые изображения, p50/p95/p99 и обе стороны переходов по [контракту тайминга](../presentation/presentation-timing.md#что-измерять-отдельно). Software Vulkan и возврат Present не заменяют эти измерения.
