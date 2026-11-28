# Тайминг: симуляция, источник, движение и показ

При рывке отдельно измеряйте интервалы EE, успешные показы новых исходников,
промежуточные позы и физическую развёртку. Частота приложения включает
повторы, но повтор готового изображения не является новой позой. Настройки
окна и cap описаны в [video.md](video.md); точный захват — в
[native-present-capture.md](native-present-capture.md).

## Текущий контракт

| Граница | Что остаётся неизменным | Проверка из корня проекта |
|---|---|---|
| `upstream/runtime/host/window.cpp::pace` → `host_simulation::Clock::deadline` (`simulation_clock.hpp`) | При отсутствии/остановке аудиоустройства `wait_until` сохраняет фазу при обычном опоздании, исключает unsigned underflow при раннем пробуждении и сбрасывает долг после двух пропущенных периодов; reset при возврате из меню. Аудиоуправление, starvation ceiling и `PS2_NO_LIMIT` независимы от FPS вывода. | `tests/test_simulation_clock.py`: 6000 шагов при 50/60 Гц для каждого cap 60/120/165/200/240; early wake, pause, stall, overflow. Не тест плавности. |
| `window.cpp::service_gpu_presentation` → `gpu.cpp::present_again` | Обычный threaded SDL2/WGPU: `set_scheduled_presentation(true)`. `gpu::present` принимает источник с токеном, фиксирует DAR, deinterlace, поля и восемь слов blit; `present_again` меняет размер назначения и host look, не читает изменившиеся GS-регистры. При `PS2_ONE_THREAD`, `PS2_TIME` или `--frames-dir` сохраняется source-bound режим. | `tests/test_host_presentation.py`, `tests/test_gpu_present_ack.py`. |
| `gpu.cpp::present_again`: `post::drain()` → проверка `host_presentation::Boundary` (`host/presentation.hpp`) → допуск fence до acquire | Просроченный слот не отрабатывается серией presents. Меню, hide/restore, reset/load и shutdown не воскрешают ACK. Первую попытку подтверждают только для удержанного источника, по результату native call; вытесненный невидимый источник уходит с `false`, повтор — без нового ACK. Очередь не равна успеху. Прямой и worker submit вместе: максимум два живых, один при вооружённом exact capture. CPU drain сам по себе не освобождает GPU fence. | `tests/test_gpu_upload_batch.py`, `tests/test_gpu_present_ack.py`, `tests/test_present_capture.py`. |

История чересстрочных полей не определяется одним размером. В живом показе предыдущий буфер годится только после actual field scanout: равный по размеру progressive GS fallback или диагностический вывод не является полем. Повтор того же source ID и пропуск/перемотка ID тоже не продолжают историю. Два соседних поля прежнего размера по-прежнему смешиваются. Контроль host receipt и source boundary — `tests/test_gpu_present_ack.py`; отдельный interlace fixture ниже отмечен как blocked.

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
  неизменяемые endpoints. Partial suffix/model witness не является
  разрешением на показ полного кадра; FMV, неподдержанная запись, разрыв
  поколения, reset/load, изменение layout или неизвестная геометрия
  оставляют штатный источник без синтетической позы.
- `LiveSubmissions::submit` связывает точный seal с индексом отправки;
  `MotionPresenter` и `ScenePlayback` используют отдельные output color/depth
  и completion fence. CPU drain не означает GPU completion. Нельзя
  переиспользовать удержанный банк до окончания его потребителей.
  GPU интерполирует соответствующие вершины; near/far clip выполняется
  для целого треугольника, недействительные координаты и W отказывают паре.
- Дедлайн использует общий steady clock, идентичность последнего
  успешного источника и удержанный следующий; истёкшие окна не догоняются.
  `MotionLookahead` берёт времена точных source submit, не повторы или ACK.
  Приоритет нового источника, retry, меню, resize/reset и exact capture
  сохраняется. Первый успешный source ACK делается только один раз;
  midpoint и повтор не создают новый source ACK. Отказ/retirement
  непоказанного источника не объявляется успехом.
- Повтор — host-only blit удержанных пикселей и параметров. Он не
  потребляет следующий GS batch, CLUT/texture upload или историю
  interlaced fields. `post::drain` и indexed fence — разные границы;
  повторы уступают render worker и сохраняют источник в приоритете.
  Терминальный device loss не создаёт ACK; остановка Rust C API при
  acquire может не вернуть управление обработчику C++.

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
   Для порога **строго ниже 18 мс** включите `AT1_SOURCE_ACK_ROUTE=1` при обычном игровом запуске, затем сравните через `--source-acks --strict-18ms --route-range FIRST:LAST`. Журнал записывает только успешный показ нового источника, хранит до 36 000 записей и выгружается после завершения оконного владельца. Ожидаемый диапазон задаётся заранее; пропуск, повтор токена, неполный журнал и интервал ровно 18,000 мс — отказ. Захваты изображения и детальные фазовые трассы запускайте отдельно.
2. `[window-stats]`: lifetime EE, success/failure, cap; `median_ms`, `p95_ms`, `p99_ms`, `max_ms` — последние ≤240 интервалов **успешных** вызовов, объём `recent_intervals`. Median усредняет центральную пару, процентили — nearest rank. `[present-deadline]` / `presentation_deadline` — опоздание владельца *до* acquire/submit (до 240 принятых ограниченных слотов, кроме первого на новом cap); `resyncs` — опоздания ≥ периода с последней смены cap. Нет строки — нет выборки, а не нулевое опоздание.
3. Отдельный диагностический запуск `--frame-timing --hitch-ms 50` меняет режим подачи; не используйте его для async/sync A/B. Для рассмотрения locale CLUT добавьте `--qa-clut-observe`: `[hitch-gif]` различает prepare/write, encode, finish, submit, release, poll; `[hitch-clut]` — пригодность повторного использования и запроса, вызвавшего submit. `AT1_GPU_LIVE_TRACE_MS=10` в процессе Windows launcher (при необходимости явно через WSL interop) с `--frame-timing` **без `--hitch-ms`** не принуждает sync. `[gpu-live]` разделяет handoff drain, oldest-fence, finish, queue submit, acquire и present; первые 20 длинных вызовов и каждый сотый по фазе. `indexed_before` — учтённые submissions, не residency; `context_frame` — контекст, не доставленный кадр. Снимайте старое окно открытия и отдельно закреплённый более поздний тяжёлый song/scan или бой.
4. VRR требует независимого наблюдения: тот же выход, фиксированный desktop control, игра без readback, точный PID/flip chain. Сопоставляйте `D3DKMTGetScanLine`, `DxgKrnl/VSyncInterrupt` и PresentMon, а не счётчик окна. Для атрибуции: `TimeInQPC + MsUntilDisplayed` к IRQ 181, пары 1:1 в пределах 0.2 мс, отбросить первую/последнюю 1/3 с, только соседние IRQ с обоими совпадениями; полоса ±0.45 мс. Тогда windowed оставался на 240 Гц, borderless Immediate менял физический cadence выхода GPU вместе с cap, строгий результат равномерности — `inconclusive`. Это не оптика панели и не гарантия VRR. [Таблицы, метод и raw receipts](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/presentation-timing.md#windows-in-game-scanout).

Для привязки новых игровых источников используйте [`tools/compare_source_scanout.py`](../../../tools/compare_source_scanout.py) с PresentMon `--qpc_time` и точными QPC-связями вызовов на одном PID и swap chain. `CPUStartQPC` — начало CPU-работы, а не `Present_Start`; нельзя подбирать ближайший ACK. При отсутствии Display событий (например, в старом private desktop ETW `at1-p99-split-etw`, 0 из 1617) результат — `no_display_events`, а не соблюдение или нарушение порога. Без независимой атрибуции физическому выходу метрика остаётся `presentmon_display_only`.

Дополнительная диагностика только в отдельных прогонах:

- `AT1_RENDER_TAIL_TRACE=FIRST:LAST` (не более 256 источников) — EE→VU,
  enqueue, seal, finish/submit, worker drain, индексированный fence,
  acquire и Present. Сопоставляются общие монотонные метки; вложенные
  ожидания не складываются. `AT1_GPU_LIVE_TRACE_MS=5` с
  `AT1_SOURCE_ACK_ROUTE=1` и `AT1_HOST_PRESENT_TAIL=1` буферизуют медленные
  фазы до выхода. Для источника движения `AT1_MOTION_INGRESS_TRACE=FIRST:LAST`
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
  не изменение штатного лимита. `tests/run_direct_clut_wgpu.py --locale-reuse`
  проверяет reuse и режим наблюдения.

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
python -m pytest -q tests/test_host_presentation.py tests/test_compare_frame_timing.py
python tests/run_pc_input_prompts.py --presentation-only
python -m pytest -q tests/test_gpu_upload_batch.py tests/test_gpu_present_ack.py
python -m pytest -q tests/test_simulation_clock.py tests/test_engine_scene_motion.py
python tests/run_qmap_apron_wgpu.py --complete-motion-only
```

`run_qmap_apron_wgpu.py --authored-suffix` проверяет порядок частичного
набора, а `--complete-motion-only` — clear, текстурированную сетку и HUD
с независимым попиксельным эталоном. `test_engine_scene_motion.py`
проверяет слоты, окклюзию, material refusal и разные цели.

Для Linux WGPU с `AT1_LINUX_WGPU_ROOT`:

```sh
AT1_BENCH_QHD_MOTION=gpu python -m pytest -qs tests/test_engine_scene_motion.py::test_qhd_motion_benchmark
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


## Незакрытая проверка

`tests/run_gpu_presentation.py` сохранён из-за уникальных checks capture
deadline, rewind/suspend и interlaced fields. Его старый извлекаемый
`OwnedMidpointRepeat` больше не существует в production gpu.cpp:
этот harness не является текущей runnable проверкой. До адаптации
перечисленные проверки нельзя считать прошедшими. Актуальные
CPU/source owners проверяются командами выше; bounded CT16 readback —
`tests/test_bounded_gpu_readback.py`.
