# Тайминг: симуляция, источник, движение и показ

При рывке отдельно измеряйте интервалы EE, успешные показы новых исходников,
промежуточные позы и физическую развёртку. Частота приложения включает
повторы, но повтор готового изображения не является новой позой. Настройки
окна и cap описаны в [video.md](video.md); точный захват — в
[native-present-capture.md](native-present-capture.md).

## Текущий контракт

| Граница | Что остаётся неизменным | Проверка из корня проекта |
|---|---|---|
| `upstream/runtime/host/window.cpp::pace` → `host_simulation::Clock::deadline` (`simulation_clock.hpp`) | При отсутствии/остановке аудиоустройства `wait_until` сохраняет фазу при обычном опоздании, исключает unsigned underflow при раннем пробуждении и сбрасывает долг после двух пропущенных периодов; reset при возврате из меню. Аудиоуправление, starvation ceiling и `PS2_NO_LIMIT` независимы от FPS вывода. | `tests/rendering/presentation/test_simulation_clock.py`: 6000 шагов при 50/60 Гц для каждого cap 60/120/165/200/240; early wake, pause, stall, overflow. Не тест плавности. |
| `window.cpp::service_gpu_presentation` → `gpu.cpp::present_again` | Обычный threaded SDL2/WGPU: `set_scheduled_presentation(true)`. `gpu::present` принимает источник с токеном, фиксирует DAR, deinterlace, поля и восемь слов blit; `present_again` меняет размер назначения и host look, не читает изменившиеся GS-регистры. При `PS2_ONE_THREAD`, `PS2_TIME` или `--frames-dir` сохраняется source-bound режим. | `tests/test_host_presentation.py`, `tests/rendering/presentation/test_gpu_present_ack.py`. |
| `gpu.cpp::present_again`: `post::drain()` → проверка `host_presentation::Boundary` (`host/presentation.hpp`) → допуск fence до acquire | Просроченный слот не отрабатывается серией presents. Меню, hide/restore, reset/load и shutdown не воскрешают ACK. Первую попытку подтверждают только для удержанного источника, по результату native call; вытесненный невидимый источник уходит с `false`, повтор — без нового ACK. Очередь не равна успеху. Прямой и worker submit вместе: максимум два живых, один при вооружённом exact capture. CPU drain сам по себе не освобождает GPU fence. | `tests/rendering/source_memory/test_gpu_upload_batch.py`, `tests/rendering/presentation/test_gpu_present_ack.py`, `tests/rendering/presentation/test_present_capture.py`. |

История чересстрочных полей не определяется одним размером. В живом показе предыдущий буфер годится только после actual field scanout: равный по размеру progressive GS fallback или диагностический вывод не является полем. Повтор того же source ID и пропуск/перемотка ID тоже не продолжают историю. Два соседних поля прежнего размера по-прежнему смешиваются. Host receipt, field adjacency и границу источника проверяет `tests/rendering/presentation/test_gpu_present_ack.py`.

<a id="ordered-model-motion-admission"></a>
### Допуск упорядоченной нативной сцены

Штатный PLAYER соединяет `window.cpp::service_gpu_presentation`,
`gpu.cpp::present_scheduled_picture`, `scheduled_motion_pair`,
`scene_motion_output.hpp` и `engine/motion_presenter.cpp`.
`fps_limit` ограничивает число показов, `interpolation_hz` задаёт сетку
промежуточных поз (120/144/165/200/240 Гц). Пара 60→240 может дать три
разные промежуточные позы. Вывод конкретной подтверждённой пары может
задержаться на один исходный тик; EE, музыка и ввод не замедляются.

- `gpu.cpp::seal_pc_scene` / `hwdraw.cpp::scene_seal` связывают фактический
  source token, layout и порядок записей, а не номер VBlank по арифметике.
  Для полного рецепта требуются clear цвета и глубины, известные авторы
  всех слоёв, стабильные identity/lifetime, topology/material и
  неизменяемые endpoints (`HeldSceneTarget`: color + depth, не текущие
  изменяемые views и не один sealed color). Частичный suffix/model witness не является
  разрешением на показ полного кадра; FMV, неподдержанная запись, разрыв
  поколения, reset/load, изменение layout или неизвестная геометрия
  оставляют штатный источник без синтетической позы.
- `LiveSubmissions::submit` связывает точный seal с индексом отправки;
  `MotionPresenter` и `ScenePlayback` используют отдельные output color/depth
  и точный индексированный fence с эпохой очереди. `try_record` делает
  не более одной попытки на каждый из трёх внутренних слотов пары, с
  отдельным encoder и банком. `take_ready` выдаёт результат только после
  наблюдённого completion этой попытки; `post::drain()` отдаёт владение
  рабочим потоком, но не доказывает completion GPU. Отмена не разрешает
  переиспользовать банк до окончания его потребителей.
  GPU интерполирует соответствующие вершины; near/far clip выполняется
  для целого треугольника, недействительные координаты и W отказывают паре.
- Дедлайн использует общий steady clock, идентичность последнего
  успешного источника и удержанный следующий. Для расчёта пары берётся
  `LiveSubmissions::seal_produced` конкретного source submit, не время
  повтора или ACK. Внутренний слот живёт
  в `[deadline, expires)` до дедлайна следующего источника. Он не ждёт
  worker/GPU, не забирает токен и не вытесняет исходный кадр, retry,
  меню или точный захват. После acquire допуск проверяется повторно: если
  слот уже истёк, drawable закрывают последним показанным оригиналом, а
  не устаревшей позой и не досрочным показом следующего источника. Первый
  успешный source ACK выдаётся один раз; midpoint и повтор его не создают.
- Повтор — host-only blit удержанных пикселей и параметров. Он не
  потребляет следующий GS batch, CLUT/texture upload или историю
  interlaced fields. Уже показанный источник уступает занятому submit
  worker и оставляет резерв GPU-бюджета для следующего источника. После
  передачи владения проверяется, не завершился ли первый показ за это время.
  Видимый источник без midpoint откладывает idle repeat на 34 мс, в том
  числе на Vulkan/Metal и DX12 с отдельным submit. Новая картинка, retry
  и явный redraw обходят только эту задержку.
- `SurfacePresent → release → completion poll`: после освобождения
  drawable наблюдается completion именно этой отправки blit, даже при
  непустой очереди. Это освобождает кредит, не создавая source ACK.
  Возвращённый device loss завершает исходный запрос с `false`, не с
  успехом; abort внутри Rust C API может не вернуть управление C++.

**Подготовка до дедлайна.** При штатном многопоточном Windows-пути с
игровым таймером передача источника на рендер может начаться до `pace()`,
но acquire для этого токена ждёт `SourceEdge`; ранняя отправка не
подтверждает ввод. Открытие границы будит окно с учётом ревизии wake.
Без интерполяции окно проверяет готовый новый источник и до следующего
GS-задания; это не обходит cap, игровой таймер, меню или захват, и не
резервирует слот повтора. `ee-source-edge` измеряет от возврата
`post_present()` до открытия границы, без последующего wake окна.

Незакрытая граница: частичное покрытие сцены (например, world/decoration
или отдельный Encounter HUD) не доказывает полноту всей кампании;
необходимы успешные показы отличающихся промежуточных поз на обычном
PLAYER и отдельные замеры бюджета. Не обещайте 4 мс из offscreen fixture
или значения настройки. Соблюдайте исходный игровой camera shake
(Event/1.evd: `0x7ffff0b6(2,-1)`, до диалога); не подавляйте его общей
интерполяцией всей картинки.

## Как снимать время

1. Одинаковая сборка/настройки, изолированная карта, сценарий ввода и frame IDs. Эталон — `tools/probe_portable.py --frame-timing` без readback. `tools/compare_frame_timing.py` сопоставляет одинаковые ID: по умолчанию весь замер, `--range` — совпадающее окно. При `--source-acks` столбец `app_budget` проверяет точный P99 ≤20 мс, медиану ≤25 мс и полноту ожидаемых исходных токенов в выбранном активном окне; неполный ряд, даже с низким P99, не проходит. Добавьте `--require-source-budget` вместе с явными `--range`: отчёт сохраняется, а код возврата 1 означает, что кандидат (не контроль) не прошёл хотя бы одно окно. Сохраняйте число источников, CPU и workload, а не одно среднее FPS.
   Для цели «ни одного пика» используйте `--strict-20ms` с этими же `--source-acks` и `--range`. Даже при хорошем P99 один интервал выше 20 мс делает приёмку красной; отсутствующие исходные ACK по-прежнему не проходят.
   Для строгого порога (например, **<19 мс**) при обычном запуске включите `AT1_SOURCE_ACK_ROUTE=1`, затем сравните:

   ```sh
   python tools/compare_frame_timing.py --source-acks --strict-route-ms 19 --route-range 8:34924 \
     --before A.zip --after B.zip --output result.json
   ```

   Для **<18 мс** есть `--strict-18ms`. Журнал хранит до 36 000 успешных показов новых исходников и выгружается при завершении оконного владельца. Диапазон задаётся заранее; пропуск, повтор токена, неполный журнал или интервал, равный порогу, — отказ. Захваты и детальные фазовые трассы запускайте отдельно. `AT1_SOURCE_ACK_WINDOW=30320:30570,34820:34920` выбирает до восьми непересекающихся возрастающих окон, суммарно до 4096 исходных токенов; не смешивайте интервалы из этого журнала с полным маршрутом.
2. `[window-stats]`: lifetime EE, success/failure, cap; `median_ms`, `p95_ms`, `p99_ms`, `max_ms` — последние ≤240 интервалов **успешных** вызовов, объём `recent_intervals`. Median усредняет центральную пару, процентили — nearest rank. `[present-deadline]` / `presentation_deadline` — опоздание владельца *до* acquire/submit (до 240 принятых ограниченных слотов, кроме первого на новом cap); `resyncs` — опоздания ≥ периода с последней смены cap. Нет строки — нет выборки, а не нулевое опоздание.
3. Отдельный диагностический запуск `--frame-timing --hitch-ms 50` меняет режим подачи; не используйте его для async/sync A/B. Для рассмотрения locale CLUT добавьте `--qa-clut-observe`: `[hitch-gif]` различает prepare/write, encode, finish, submit, release, poll; `[hitch-clut]` — пригодность повторного использования и запроса, вызвавшего submit. `AT1_GPU_LIVE_TRACE_MS=10` в процессе Windows launcher (при необходимости явно через WSL interop) с `--frame-timing` **без `--hitch-ms`** не принуждает sync. `[gpu-live]` разделяет handoff drain, oldest-fence, finish, queue submit, acquire и present; первые 20 длинных вызовов и каждый сотый по фазе. `indexed_before` — учтённые submissions, не residency; `context_frame` — контекст, не доставленный кадр. Снимайте старое окно открытия и отдельно закреплённый более поздний тяжёлый song/scan или бой.
4. VRR требует независимого наблюдения: тот же выход, фиксированный desktop control, игра без readback, точный PID/flip chain. Сопоставляйте `D3DKMTGetScanLine`, `DxgKrnl/VSyncInterrupt` и PresentMon, а не счётчик окна. Для атрибуции: `TimeInQPC + MsUntilDisplayed` к IRQ 181, пары 1:1 в пределах 0.2 мс, отбросить первую/последнюю 1/3 с, только соседние IRQ с обоими совпадениями; полоса ±0.45 мс. Проверить равномерность отдельно от совпадения частоты;
   неподтверждённый результат помечать `inconclusive`. Это наблюдение выхода
   GPU, не оптика панели и не гарантия VRR для другой конфигурации.

Для привязки новых игровых источников используйте [`tools/compare_source_scanout.py`](../../../tools/compare_source_scanout.py) с PresentMon `--qpc_time` и точными QPC-связями вызовов на одном PID и swap chain. `CPUStartQPC` — начало CPU-работы, а не `Present_Start`; нельзя подбирать ближайший ACK. При отсутствии событий Display результат — `no_display_events`, а не соблюдение или нарушение порога. Без независимой атрибуции физическому выходу метрика остаётся `presentmon_display_only`.

Дополнительная диагностика только в отдельных прогонах:

- `AT1_RENDER_TAIL_TRACE=FIRST:LAST` (не более 256 источников) — EE→VU,
  enqueue, seal, finish/submit, worker drain, индексированный fence,
  acquire и Present. Сопоставляются общие монотонные метки; вложенные
  ожидания не складываются. `AT1_GPU_LIVE_TRACE_MS=5` с
  `AT1_SOURCE_ACK_ROUTE=1` и `AT1_HOST_PRESENT_TAIL=1` буферизуют медленные
  фазы до выхода. Добавьте `--route-phases` к строгому сравнению, чтобы
  сопоставить CPU-фазы с худшими интервалами ACK. Объединение пересечений
  не считает вложенные интервалы дважды. Отсутствующая запись означает
  отсутствие данных, не нулевую стоимость; это не GPU timestamp и не
  автоматическое определение причины. Для источника движения `AT1_MOTION_INGRESS_TRACE=FIRST:LAST`
  (до 64 VBlank, запуск до следующего VBlank) различает writer/owned/stamped,
  decoded/tag, kick/matched/admitted и seal. Число принятых записей само
  по себе не подтверждает полное покрытие.
- `gs.cpp`: `PS2_TRACE_DRAWS=<frame>[,<count>]`
  и `PS2_TRACE_VERTS=<first>,<last>` — специальные draw traces,
  а не сравнение скорости обычного PLAYER; трассировка может оставить
  исходные пакеты вместо нативной замены.
- DX12/FXC и app-local DXC сравнивайте на одном EXE и маршруте,
  подтверждая фактический compiler; Vulkan enumeration не доказывает
  успешное Surface admission. Fatal device-loss, acquire и present
  failures требуют отдельно сохранённой причины и не равны timeout.
- В тяжёлой сцене CLUT учитывайте физические dispatch отдельно от
  записей; у обычного `gpu::load_clut` лимит 512 реально исполняемых
  loads на submit. `AT1_CLUT_SUBMIT_LOADS_QA` — диагностический контроль,
  не изменение штатного лимита. Не принимайте число запросов или
  повторное использование slot за число реально исполненных dispatch.

<a id="native-density-125-timing"></a>
### Кампания и плотность

**Тяжёлая сцена волн (Windows, QHD/125%).** Из корня репозитория в `agent-work-main`, с абсолютными `PLAYER` и `GAME_DATA`, каждый прогон на отдельной карте:

```sh
../../scripts/agent-storage run --task at1-wave-timing --keep out/public-probe.zip -- \
  bash -c '
    args=(); while IFS= read -r tap; do args+=(--press "$tap"); done < tests/fixtures/opening-wave-inputs.txt
    exec ../../scripts/agent-python -B tools/probe_portable.py --route --root "$1" --game-data "$2" \
      --resource-pack localization/ru-opening/nemo.at1pack --gpu-backend dx12 \
      --width 2560 --height 1440 --render-percent 125 --widescreen 1 \
      --fps-limit 240 --present-mode fifo --frame-latency 0 --frames 31000 --timeout 1040 \
      --frame-timing --real-audio "${args[@]}"
  ' _ "$PLAYER" "$GAME_DATA"
```

Сравните два `public-probe.zip` через `tools/compare_frame_timing.py --range 27300:27400`. Это 101 интервал EE; проверьте тот же ввод, EE cycles, число исходных кадров и реальный DX12/DXC на RX 6800 XT. Очередь рендера сдвигает счётчик фигур относительно строк EE; для сопоставления работы сцены сравните накопленные фигуры до EE 27299 и после окончания эффекта, когда накопленные счётчики сошлись (в контрольном замере — к EE 30000). Критерии: p50 ≤25 мс и p99 ≤20 мс; p95 и максимум сообщайте отдельно. Для пикселей повторите маршрут с `--present-frame` вместо `--frame-timing --real-audio` (например, 27335 и 27366–27370). Окно не измеряет физическую развёртку.

### Компонентные проверки

```sh
python -m pytest -q tests/test_host_presentation.py tests/rendering/presentation/test_compare_frame_timing.py
python tests/run_pc_input_prompts.py --presentation-only
python -m pytest -q tests/rendering/source_memory/test_gpu_upload_batch.py tests/rendering/presentation/test_gpu_present_ack.py
python -m pytest -q tests/rendering/presentation/test_simulation_clock.py tests/rendering/presentation/test_engine_scene_motion.py
python tests/run_qmap_apron_wgpu.py --complete-motion-only
```

`run_qmap_apron_wgpu.py --authored-suffix` проверяет порядок частичного
набора, а `--complete-motion-only` — clear, текстурированную сетку и HUD
с независимым попиксельным эталоном. `tests/rendering/presentation/test_engine_scene_motion.py`
проверяет слоты, окклюзию, material refusal и разные цели.

Для Linux WGPU с `AT1_LINUX_WGPU_ROOT`:

```sh
AT1_BENCH_QHD_MOTION=gpu python -m pytest -qs tests/rendering/presentation/test_engine_scene_motion.py::test_qhd_motion_benchmark
python tests/benchmark_native_qhd_draw.py --compare HEAD
```

`AT1_BENCH_QHD_MOTION=1` — без GPU timestamps; Windows с LLVM-MinGW,
wgpu-native 29.0.1.1: `tests/run_qhd_motion_windows.ps1 -Compiler <clang++.exe>
-WgpuRoot <SDK>` (опционально `-GpuTimestamps`). Bench загружает две
позы до замера, проверяет три положения по независимому эталону на
3200×1800 и измеряет encode/submit и через собственный fence. Это
вложенные, не суммируемые интервалы; тест не включает EE, подготовку
исходной сцены, окно и Present.

Изолированный сравнительный запуск и дополнительные phase counters:
[native-player-baseline.md](../../testing/native-player-baseline.md).

`tests/rendering/presentation/test_gpu_present_ack.py` исполняет GPU/host admission и `MotionPresenter`
на управляемой границе raster/WGPU: видимый idle grace, retry, field
adjacency, просроченная подача и отрицательные контроли потери токена,
viewport, window receipt и обхода cap. `tests/rendering/presentation/test_runtime_scene_motion.py`
исполняет ветку `runtime-motion` того же `gpu_present_ack_cpu.cpp` и
проверяет два полных источника, три слота 240 Гц,
точные source/draw fences, отказ и просрочку acquire, resize/reset, смену
lifetime и возврат кредита после `SurfacePresent → release → completion poll`.
Capture deadline и отмена также проверяются в `tests/rendering/presentation/test_present_capture.py`.
CPU fixture не заменяет Windows PLAYER; `test_shader_startup.py` отдельно
компилирует полный `gpu.cpp`.
