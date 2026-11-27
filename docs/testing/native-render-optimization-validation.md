# Нативный рендер: копии, повторная работа и проверка оптимизаций

Этот документ сохраняет исходную компонентную проверку PR #41. После неё
PR #41 получил отдельную Windows qualification и был влит; следующие
оптимизации поверх main с PR #39–#52 описаны в
[продолжении проверки pipeline](native-pipeline-followup-validation.md).

Основа изменения — `main` `1d14e52005ab5dca01cbc75725ea3b28665548a6`.
Локальная проверка выполнена 26 ноября 2026 года на Linux, LLVM 19.1.7,
wgpu-native 29.0.1.1 и Vulkan llvmpipe. Это компонентные и offscreen
проверки; обычный Windows PLAYER и игровой маршрут на RX 6800 XT здесь
не запускались. До такой приёмки изменение предназначено для draft PR.

## Что изменяется в работающем пути

| Владелец | Изменение | Сохранённый контракт |
|---|---|---|
| `hwdraw.cpp::scene_seal_texture`, `gpu.cpp::seal_pc_scene` | Обычный native source удерживает color texture, которую final blit читает напрямую. | Точный выбранный банк, порядок draw/seal, исходный токен, ACK и старые packed readers. |
| `engine/wgpu_effect.cpp` | Небольшой ограниченный кэш точных immutable диапазонов вершин. | Позиции, W, UV, цвет, Z, материалы, scissor, порядок и отдельные recording lifetimes. |
| `gpu.cpp::ResidentTextures` | Холодный алиас общего payload читает уже запланированный resident range в том же encoder. | Инициализирующая host upload, отдельный descriptor, поколение, владелец и полные CPU-байты для диагностики. |
| `engine/effect_projection.cpp`, `authored_effect_ingress.cpp` | Матрица подготавливается один раз на wave; live mode-5 continuation получает уже вычисленную проекцию. | Точные VU-регистры, допустимый caller/owner, continuation, yield и остальные побочные записи. |
| `tools/build_optimization.py`, `cmake/optimization.cmake` | Явно выбираемые ThinLTO и IR PGO с реальной проверкой компилятора и содержимого профиля. | По умолчанию `off`; без fast-math, изменения ISA, `fp-contract` или правил симуляции. |

### Неизменяемый цвет вместо обязательного SceneSeal copy

`SceneTexture` удерживает C handles самой texture и её view. Lease живёт
через последний present/repeat или явный capture. Записанный, но ещё не
отправленный seal также держит отдельный lease в ленте команд. Уничтожение
старого `Gen`, смена размера и задержанный потребитель не освобождают
используемое изображение.

Перед следующей записью `writable_scene` отделяет color target. При полном
открывающем очищении старый цвет не нужен, поэтому копии нет. При частичной
записи `SceneFork` переносит весь прежний цвет в новую цель в точной позиции
ленты. Представление источника читает только цвет; рабочая depth plane
остаётся общей, чтобы последующие частичные draw сохраняли окклюзию.
Это не immutable color/depth snapshot для интерполяции.

До четырёх освобождённых targets можно использовать повторно после записи
всех ссылающихся на них команд и истечения leases. Пул ограничен 128 MiB
по сумме собственных color/depth/shadow planes; общая depth считается
консервативно несколько раз. При помещении в пул освобождаются cached
bind groups, которые могли бы скрыто удерживать чужие color views. Активные
цели и ресурсы, удерживаемые уже записанными GPU-командами, не входят в этот
лимит; он не является пределом всей памяти renderer.

При отказе выделения нового color target или роста scratch WebGPU scopes
отбрасывают ошибочные handles; при отказе зеркала снимается допуск самого
банка, даже если его цвет уже отделён. Ошибки bind group подчиняются обычной
политике renderer; на каждый показ кадра scope не открывается.
FMV, ordered classic, benchmark/replay и private midpoint
сохраняют packed-путь. Удержание wide-банка до переключения на фильм и
обычного 4:3-банка проверяет поколение исходной texture, непрерывность
токенов, геометрию вывода и физические записи RGB/Z.

`blit.wgsl` получает третье binding для texture; packed readers связывают
маленькую dummy texture. Native texel проходит `pack4x8unorm` /
`unpack4x8unorm`, чтобы получить те же байтовые значения, что и storage
buffer. Прямая UNORM выборка без этой нормализации дала различие последнего
бита в фильтрации и не прошла полное сравнение пикселей.

### Точные вершины и холодные алиасы текстур

Кэш вершин содержит восемь записей до 64 KiB каждая. Ограничение применяется
к capacity CPU vector, поэтому почти целиком отсечённый большой вход не
удерживает скрытую большую allocation. CPU storage не превышает 512 KiB;
дополнительные GPU pages, закреплённые именно кэшем, также ограничены
512 KiB, отдельно от текущей streaming page и живых recordings.

MRU-проверка сравнивает все байты; остальные кандидаты сначала проверяют
hash, затем все байты. Изменяющийся поток после восьми промахов проверяется
раз в 32 допустимые подготовки. Ставший стабильным поток восстанавливает
попадания не позже чем за 64 такие подготовки. Кэш не объединяет draw и не
меняет порядок. Материалы, target и scissor принадлежат каждому recording.

У холодных texture aliases повторное использование разрешено только после
найденной warming-копии в текущем плане, на неперекрывающемся более позднем
диапазоне arena. Будущий serial и исчезнувший receipt не доказывают готовность
байтов. При неправильном порядке или перекрытии план residency отменяется:
полный CPU arena всё ещё существует, поэтому обычный upload восстанавливает
все текущие байты. Weak key receipts ограничены 4096; rollover выполняется
на прежней границе submit.

## Измеренный объём работы

| Компонентный сценарий | До | После |
|---|---:|---:|
| Копирование цвета обычного source 3200×1800 | 23 040 000 байт texture→buffer | 0 байт обязательного seal copy |
| 120 последовательных полных открывающих clear одного native bank | Обязательная packed copy каждого seal | 0 color copies; одна дополнительная color allocation после прогрева |
| 300 одинаковых групп по два quad | 300 uploads | 1 upload, 480 байт, 1 buffer |
| Четыре холодных алиаса по 8192 байта, включая четыре descriptors | 32 832 байта host upload | 8256 байт host upload |
| Проверка 16 coefficients матрицы wave | На каждую strip | Один раз на wave |

23 040 000 байт — полезный RGBA payload, а не замер транзакций VRAM.
Для 60 таких новых источников в секунду арифметически исключается
1 382 400 000 байт payload copies в секунду. Частичные последующие записи
могут потребовать `SceneFork`; это число нельзя считать безусловной экономией
во всех кадрах или прогнозом FPS.

Подробные замеры подготовки геометрии находятся в
[проверке vertex reuse](native-vertex-reuse-validation.md). Стабильная
геометрия выигрывает; динамический 128-quad сценарий имел медиану на 8,8%
выше прежней при широком перекрывающемся шуме. Универсального ускорения
CPU или устранения игрового hitch из этих измерений не следует.

## Проверки и воспроизведение

| Проверка | Что она доказывает |
|---|---|
| `test_scene_texture_seal.py` | Реальные GPU pixels и счётчики copies/allocations: partial-write fork, depth, resize, поздний capture, два ещё не отправленных источника, 120 clear, отказ allocation и восстановление. |
| `test_native_film_holds_wgpu.py` | Точная RGBA-сверка цельного point-sampled вывода с исходными полосами через игровую VRAM; восемь native pixel oracles, удержание wide/4:3 и отзыв допуска при RGB/Z/token/layout/scale изменениях. Вход синтетический, без retail assets. |
| `run_native_blit_linux.py` | Полное побайтное равенство packed/direct final blit при QHD, 4K, нечётных размерах, уменьшении, смешанном масштабе осей и scissor. |
| `test_engine_vertex_reuse.py` | Независимость записей, точность всех полей вершин, eviction/reset, границы памяти и adaptive miss policy. |
| `test_resident_texture_alias.py` | Production planner/upload/encode на WGPU: 18 полных побайтных readbacks arena, семь allocation refusals, stale serial/identity, перекрытие и лимит ключей. |
| Два целевых `test_native_hd.py` | Полный `gpu.cpp`, modes 0/1/2: residency reuse и отсутствие закрепления/повторного принятия истёкшего CPU-владельца. |
| `test_effect_projection.py`, `test_effect_recipe.py` | Точная проекция, runtime continuation admission/refusal и, при наличии retail ELF/AOT, сравнение реального исходного продолжения. |
| `test_build_optimization.py` | Настоящие compile/link/run ThinLTO и PGO, замена профиля по тому же пути, static functions после переноса исходников, неверный профиль/игнорирующий флаги компилятор и SOURCE export/import. |
| `test_shader_startup.py`, `test_gpu_upload_batch.py`, native scene fixtures | Compatibility binding, startup refusal, source order и прежние границы upload/submit. |

Отрицательный контроль `writable_scene`, заменённого на `return old`,
завершается сообщением `FAIL write reused pinned storage`. Старый
`wgpu_effect.cpp` не проходит upload-count assertion нового geometry fixture.
Прежний `at1_effect_graph_cut.hpp` не проходит assertion mode-5 reuse.
Это проверки чувствительности тестов; мутированные файлы не входят в проект.

Linux GPU job использует pinned Python package `wgpu==0.33.0` и дополнительно
проверяет C API version `0x1d000101`. Для локального запуска нужен SDK с
`include/webgpu/{webgpu,wgpu}.h` и `lib/libwgpu_native.so`, принадлежащими
этой версии, а также Vulkan ICD. Из корня проекта, с отдельным каталогом
для каждого запуска:

```sh
export CXX=clang++-18
export AT1_LINUX_WGPU_ROOT=/absolute/path/to/wgpu-sdk
export AGENT_OUT_DIR=/absolute/path/to/run-output
mkdir -p "$AGENT_OUT_DIR"
python -m pytest -q tests/test_scene_texture_seal.py \
  tests/test_engine_vertex_reuse.py tests/test_resident_texture_alias.py
python -m pytest -q \
  tests/test_native_hd.py::NativeHD::test_resident_dds_reuse_across_submits \
  tests/test_native_hd.py::NativeHD::test_gpu_residency_does_not_pin_cpu_cache_or_reuse_expired_identity
python tests/run_native_blit_linux.py --out "$AGENT_OUT_DIR/native-blit"
python -m pytest -q tests/test_build_optimization.py
```

Assertions включены. Полный immutable-color WGPU fixture прошёл также
с ASan/UBSan. Локальные sanitizer-прогоны оставляют ASan/UBSan;
только LeakSanitizer отключён через `ASAN_OPTIONS=detect_leaks=0`, поскольку
он не работает под ptrace этого окружения. Проверки с исходным ELF и private
captures локально явно пропускаются; они не считаются успешно пройденными.
`native-aot` CI использует настоящий `game-data/boot.elf` и генерирует oracle.
Подробности HSE — в [отдельном отчёте](native-effect-projection-validation.md).
Исправление конфликтующих флагов RGBA8/CLUT и границы film/hold-проверки
описаны в [отчёте film/hold](native-film-hold-validation.md). В отдельном
replay японского `AT_OP01.SFD` совпали все каналы point и blend — в
каноническом scanout и после blit. Это не проверка всех retail-роликов.

## Что ещё необходимо перед приёмкой

Один интегрированный Windows PLAYER нужно собрать штатным способом и
сравнить с базой на одинаковом вводе, DX12/DXC, QHD/125%, реальном звуке
и изолированном сохранении. Проверяются сцена волн, вход/выход FMV, wide и
4:3, dialogue/HUD, resize/menu/reset, повтор источника и exact capture.
Нужны совпадение игровых результатов и исходных ACK, полные изображения,
EE/app-present p50/p95/p99/max и память. Этот документ не заменяет такой
прогон. ThinLTO/PGO требуют отдельного профиля реального маршрута; стоимость
линковки полного AOT и RAM Windows runner пока не измерены.

## Оставшиеся направления

1. **Полная интерполяция сцены.** Нужен producer всей упорядоченной сцены с
   identity, материалами, pose/camera и разрывами, включая world, particles
   и HUD. Текущие Draw/Init/Legacy и feedback участки этого доказательства
   не дают. Новый color lease не содержит immutable depth и не открывает
   этот допуск. Изменения очереди motion slots из отдельных PR #39/#40 сюда
   не перенесены.
2. **Новые HSE-семейства.** `project_quad` — проверенный primitive; modes
   0/6/7 и layered `0x17E110` требуют source-precision composer, TEXA/direct
   HSE и всех side effects/continuations. Хеш или адрес исходного тела не
   восстанавливает алгоритм. Их admission остаётся закрытым.
3. **Перекрытие работы submit worker.** CPU arena уже принадлежит `post::Job`
   и передаётся через swap. `drain()` защищает общие GPU data/params, blit
   uniform, CLUT/cache и очередь/поверхность. Для его снятия нужны отдельные
   GPU ресурсы нескольких работ и доказанный порядок их использования;
   второй CPU arena сам по себе проблему не решает.
4. **Следующий CPU hotspot.** SIMD setup/VU, native strings/LZR, pipeline
   caching и prewarm уже существуют. Следующий SIMD путь следует выбирать
   по текущему профилю. У texel upload сохраняются требования к PS2 address,
   mask, tail/overlap и revisions; общего ISA или fast-math переключателя нет.

Историческое время `CommandEncoderFinish` — CPU wall time старой сборки,
а не самостоятельное GPU-ожидание. Оно не служит основанием убирать fences
или обещать 240 Гц. Новые изменения уменьшают конкретно подтверждённую работу;
игровой выигрыш должен установить парный Windows-прогон.
