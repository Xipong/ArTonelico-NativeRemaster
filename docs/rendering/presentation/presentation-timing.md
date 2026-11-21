# Тайминг: кто производит картинку и кто её показывает

Если игра дёргается, сначала отделите **интервал EE**, **смену исходного изображения**, **завершение app present** и **развёртку дисплея**. Ускорение одного не доказывает ускорения остальных. [Окно, режим и cap](video.md) · [Захват конкретного изображения](native-present-capture.md).

## Владельцы

| Граница | Что остаётся неизменным | Проверка из корня проекта |
|---|---|---|
| `upstream/runtime/host/window.cpp::pace` → `host_simulation::Clock::deadline` (`simulation_clock.hpp`) | При отсутствии/остановке аудиоустройства `wait_until` сохраняет фазу при обычном опоздании, исключает unsigned underflow при раннем пробуждении и сбрасывает долг после двух пропущенных периодов; reset при возврате из меню. Аудиоуправление, starvation ceiling и `PS2_NO_LIMIT` независимы от FPS вывода. | `tests/test_simulation_clock.py`: 6000 шагов при 50/60 Гц для каждого cap 60/120/165/200/240; early wake, pause, stall, overflow. Не тест плавности. |
| `window.cpp::service_gpu_presentation` → `gpu.cpp::present_again` | Обычный threaded SDL2/WGPU: `set_scheduled_presentation(true)`. `gpu::present` принимает источник с токеном, фиксирует DAR, deinterlace, поля и восемь слов blit; `present_again` меняет размер назначения и host look, не читает изменившиеся GS-регистры. При `PS2_ONE_THREAD`, `PS2_TIME` или `--frames-dir` сохраняется source-bound режим. | `tests/test_host_presentation.py`, `tests/run_gpu_presentation.py --linux-only`; без флага — также Windows CPU fixture и синтаксис TU. |
| `gpu.cpp::present_again`: `post::drain()` → проверка `host_presentation::Boundary` (`host/presentation.hpp`) → допуск fence до acquire | Просроченный слот не отрабатывается серией presents. Меню, hide/restore, reset/load и shutdown не воскрешают ACK. Первую попытку подтверждают только для удержанного источника, по результату native call; вытесненный невидимый источник уходит с `false`, повтор — без нового ACK. Очередь не равна успеху. Прямой и worker submit вместе: максимум два живых, один при вооружённом exact capture. CPU drain сам по себе не освобождает GPU fence. | `tests/test_gpu_upload_batch.py`, `tests/test_gpu_present_ack.py`, `tests/test_present_capture.py`. |

Повтор готового изображения не создаёт позу. Реестр 30 актёров `0xd11e20` подтверждает identity/регистрацию/диалоговые anchors, но не всю цепочку pose → camera → VU. Для интерполяции нужны два render-only снимка с совпадающими поколениями и обработкой разрывов; нельзя писать результат в игровое состояние. Отдельный эксперимент с подтверждённым midpoint может занять существующий слот, но не ACK оригинала.

**Повтор на дедлайне.** Host-only blit идёт после уже отправленных полей или PC scene на той же очереди; даже первый показ удержанного источника не отправляет следующий GS batch. Uploads, arena, CLUT и decode остаются у следующего источника. В контроле 768 transfers и deadline 240 FPS во время записи: всё должно остаться в очереди и исполниться по порядку следующим source submit (sync и оба worker modes). Только при полученном drawable нужен blit uniform; совпадающие восемь слов используются повторно. Изменение полей, viewport или host look записывает новый tuple. Если callback device-lost вернул управление после acquire, дальнейшая работа останавливается до создания view, владелец ACK не меняется. Abort внутри Rust `wgpuSurfaceGetCurrentTexture` не возвращает управление C++.

## Как снимать время

1. Одинаковая сборка/настройки, изолированная карта, сценарий ввода и frame IDs. Эталон — `tools/probe_portable.py --frame-timing` без readback. `tools/compare_frame_timing.py` сопоставляет одинаковые ID: по умолчанию весь замер, `--range` — совпадающее окно. Сохраняйте число источников, CPU и workload, а не одно среднее FPS.
2. `[window-stats]`: lifetime EE, success/failure, cap; `median_ms`, `p95_ms`, `p99_ms`, `max_ms` — последние ≤240 интервалов **успешных** вызовов, объём `recent_intervals`. Median усредняет центральную пару, процентили — nearest rank. `[present-deadline]` / `presentation_deadline` — опоздание владельца *до* acquire/submit (до 240 принятых ограниченных слотов, кроме первого на новом cap); `resyncs` — опоздания ≥ периода с последней смены cap. Нет строки — нет выборки, а не нулевое опоздание.
3. Отдельный диагностический запуск `--frame-timing --hitch-ms 50` меняет режим подачи; не используйте его для async/sync A/B. Для рассмотрения locale CLUT добавьте `--qa-clut-observe`: `[hitch-gif]` различает prepare/write, encode, finish, submit, release, poll; `[hitch-clut]` — пригодность повторного использования и запроса, вызвавшего submit. `AT1_GPU_LIVE_TRACE_MS=10` в процессе Windows launcher (при необходимости явно через WSL interop) с `--frame-timing` **без `--hitch-ms`** не принуждает sync. `[gpu-live]` разделяет handoff drain, oldest-fence, finish, queue submit, acquire и present; первые 20 длинных вызовов и каждый сотый по фазе. `indexed_before` — учтённые submissions, не residency; `context_frame` — контекст, не доставленный кадр. Снимайте старое окно открытия и отдельно закреплённый более поздний тяжёлый song/scan или бой.
4. VRR требует независимого наблюдения: тот же выход, фиксированный desktop control, игра без readback, точный PID/flip chain. В историческом тесте RX 6800 XT → DP → Odyssey G65B (номинал 240 Гц) сравнивались windowed и borderless Immediate cap 90/137 и borderless FIFO 60. Сопоставляйте `D3DKMTGetScanLine`, `DxgKrnl/VSyncInterrupt` и PresentMon, а не счётчик окна. Для атрибуции: `TimeInQPC + MsUntilDisplayed` к IRQ 181, пары 1:1 в пределах 0.2 мс, отбросить первую/последнюю 1/3 с, только соседние IRQ с обоими совпадениями; полоса ±0.45 мс. Тогда windowed оставался на 240 Гц, borderless Immediate менял физический cadence выхода GPU вместе с cap, строгий результат равномерности — `inconclusive`. Это не оптика панели и не гарантия VRR. [Таблицы, метод и raw receipts](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/presentation-timing.md#windows-in-game-scanout).

**Компонентные команды** (рабочие файлы — в принадлежащем запуску `agent-storage`):

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-present-cpu -- \
  /home/xipong/agent-work-main/scripts/agent-python -B -m pytest -q -p no:cacheprovider \
  tests/test_host_presentation.py tests/test_compare_frame_timing.py
/home/xipong/agent-work-main/scripts/agent-storage run --task at-present-sdl \
  --keep out/pc-input-receipt.json --keep out/host-presentation.json -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_pc_input_prompts.py --presentation-only
/home/xipong/agent-work-main/scripts/agent-storage run --task at-gpu-present \
  --keep out/gpu-presentation.json -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_gpu_presentation.py --linux-only
/home/xipong/agent-work-main/scripts/agent-storage run --task at-gpu-pressure -- \
  /home/xipong/agent-work-main/scripts/agent-python -B -m pytest -q -p no:cacheprovider \
  tests/test_gpu_upload_batch.py tests/test_gpu_present_ack.py
```

Windows host fixture исполняет функции `window.cpp` на настоящем SDL-окне частного **неактивного** desktop, с управляемым WGPU endpoint (замена источника, точный ACK, retry deadline, rollback/hide/restore и смена cap), компилирует TU с `PS2_GPU`. Старые цифры software SDL относятся к удалённому пути: ни они, ни этот fixture не измеряют GPU/scanout.

## Зафиксированные случаи: что воспроизводить

Эти числа относятся **только к указанным EXE, входам и квитанциям**, не к текущему дереву. В [снимке `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/presentation-timing.md) — исходные таблицы, SHA-256, команды и архивы для SDL, нормального открытия на 33 400 refresh, сравнения компиляторов, CLUT и VRR. Ниже — различия, нужные для следующего сравнения.

<a id="same-windows-executable-fxc-versus-app-local-dxc"></a>
- **FXC/DXC, один EXE.** `fe5fc429d60ba48f12de1e1bdb7f4be6edf221f012f67217d9f6333e661537ac`, QHD 4:3/FIFO1, RU, 2 570 refresh; менялись лишь парные x64 `dxcompiler.dll`/`dxil.dll` v1.9.2609 (1.9.2609.5), без очистки driver cache. Кадры 1530/2040/2460 совпали на fallback GS для title/System/PC Settings. Это не эквивалентность всех сцен и не доказательство устранения позднего hitch. [Исходное сравнение](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/presentation-timing.md#same-windows-executable-fxc-versus-app-local-dxc).
- **Различайте два отказа Vulkan.** Ручной scan RX 6800 XT, drawable 2560×1440, target 3200×1800, FIFO/240: `present_again`, EE 30085. На частном desktop, с разделённым repeat, cold 125% (GS 5×), FIFO/default latency/240, без readback: EE 27334, `present` → `submit` → `wgpuQueueSubmitForIndex`. На неизменённом `981e2b3` при 100%/60 с capture — тоже EE 27334. Alt+Tab не обязателен; ресурс OOM и влияние масштаба не установлены. Архив: `logs/agent-runs/at1-scenes-scan-vulkan-1bacf01718c944508ccd1a7a201655a2/kept/out/opening-qa.zip`. Иной визуальный прогон кандидата 100%/60: EE 21568, два `SuccessOptimal` acquire заняли 586 и 923 мс, затем `wgpuSurfaceGetCurrentTexture: Parent device is lost`; это длительность acquire, а не исполнения упавшей GPU-команды. `logs/agent-runs/at1-scenes-visual-candidate-3ae80cf054894e868d7acf1fc1f8ad74/kept/out/opening-qa.zip`.
- **Граница 512 CLUT loads.** `gpu::load_clut` отправляет обычный упорядоченный source batch перед **513-й реально исполняемой** загрузкой. Reuse возвращается до лимита; размер кольца и in-flight budget не изменены. Изолированный прежний A/B `b375e0f7…` на DX12/DXC (`nemo.at1pack`, одинаковый ввод, EE 31 000) — не запуск совмещённого кандидата. В offscreen Vulkan проверены native-scene pixels через границу и все 512 entries каждой из трёх палитр: `at1-clut512-native-088ee607c3534ab4a576b1c1ee8a10ea`. Это ограничение нагрузки CLUT, не всей памяти/команд и не устранение обоих сбоев Windows.
- **Контроль бывшего OOM.** `06a229ea…`, RX 6800 XT/Vulkan, cold 125%, drawable 2560×1440, target 3200×1800, GS 5×, FIFO/default latency/240, без readback и смены фокуса: достигнуты 31 000 refresh, 86 441 successful presents, **124.1/s**, не 240 FPS. EE 27300–27400: 15.01 с, максимум 520.88 мс; 45 audio underruns, 26 014 deadline resyncs, ноль oldest-fence waits. Не основание увеличивать очередь; прохождение EE 27334 не проверяет прежние acquire device loss и Alt+Tab. `at1-scenes-clut512-vulkan-6ac1f915d1d3454a96d8121cffd319fd/kept/out/opening-qa.zip`.

<a id="avoid-duplicate-scanout-on-a-sealed-native-scene"></a>
### Повторное преобразование прогрессивной сцены

`hw::scene_picture` → `gpu::present`: если progressive PC-картинка успешно завершена и скопирована в native presentation buffer, лишняя конверсия в GS scratch fields не нужна. При отказе конвертируется текущая исходная картинка; первый следующий interlaced источник не смешивается с незаписанным полем. Дальнейшая история полей, явный benchmark/replay, alpha, эффекты и симуляция сохраняются.

`d296eac3…`, Windows Release, RX 6800 XT/Vulkan, QHD/125%, FIFO/auto/240: cold 48 000 source frames без промежуточного capture/reset stats; 162 403 successful presents, 0 failures, 170.97 presents/s и 50.53 source frames/s. Префикс и настройки как у `06a229ea…`, но EXE различались не только этой правкой: EE 27300–27400 занял 15.01 → 8.88 с, EE 30000–31000 — 31.15 → 17.71 с. Остались 37 underruns, около 7.86 с audio padding и интервал 425.29 мс в первом окне. Не доказаны стабильные 240 Гц, интерполированные картинки или VRR. `at1-progressive-release-240-e7d04937d6ad40c19a9cedbbb37e4049/kept/out/opening-qa.zip`.

<a id="mixed-native-scene-submission-and-terminal-surface-errors"></a>
### Смешанная запись GS/PC scene и потеря поверхности

Render owner заканчивает запись всех passes и освобождает **свои** ссылки/учёт сцены до передачи worker; закодированные команды владеют ресурсами WGPU. Перед изменением общих буферов следующий submit дожидается job. Upload → native draw остаются в одном encoder, работают прежние budget/ACK/scene policy; синхронная диагностика остаётся синхронной. CPU fixture проверяет порядок и владение в modes 0/1/2; `tests/run_pc_scene_ct24_batch_wgpu.py` проверяет lifetime transient resources, освобождённых до encoder finish, и RGB/alpha обоих банков framebuffer. Не замер ускорения Windows.

В продолжении с 132 inputs один **тот же EXE** дал lost-device abort на `wgpuTextureRelease` с DX12/FXC и DX12/DXC. Старый и новый PLAYER на тогдашнем private desktop не прошли Vulkan surface admission до первого кадра. Это не основание менять default backend или compiler. В wgpu-native 29.0.1.1 `wgpuSurfacePresent` может вернуть `WGPUStatus_Error` без device callback: последующий release может вызвать discard и abort через C ABI. Source, retained и post-worker пути через `require_presented` сообщают ошибку, завершают точный input token отрицательно и выходят **до** нового обращения к поверхности. Acquire Timeout/Outdated/Occluded обрабатываются по-прежнему. Это остановка после ошибки, не восстановление устройства.

### Задержка при первом PSO в сцене сканирования

Контроль/кандидат Windows Vulkan: один 71-input prefix, QHD/125%, FIFO/auto, cap 240, `--frame-timing`, без readback, одинаковый bounded observer, EE 31 000 и одинаковые EE cycles. Контроль EE 30529: интервал 636.25 мс, окно 632.25 мс, аудио 0.19 мс; завершён source/ACK 30527. Из этого `wgpuDeviceCreateRenderPipeline` для ключа `0x00507213` занял 616.499 мс (не error-scope pop/device polling; оба event buffer без потерь). Тот же builder/cache теперь готовит точный CT24 FIX additive descriptor с GEQUAL и masked depth writes; значение FIX остаётся в draw, blending/depth неизменны, отказ необязательного startup не подавляет реальную попытку при draw.

| Окно EE | Холодный runtime PSO | Подготовка при старте |
|---|---:|---:|
| 30529: интервал / ожидание окна | 636.25 / 632.25 мс | 16.84 / 0.05 мс |
| 30496–30560: худший интервал | 636.25 мс | 26.32 мс |
| 27300–27400: худший интервал | 403.05 мс | 376.13 мс |

У кандидата ключ записан только при старте (449.102 мс на создание); на EE 30529 у контроля был underrun, у кандидата нет. Это стоимость одного descriptor, не разница полного времени старта. Отдельная тяжёлая CLUT-нагрузка и медленные интервалы остались. Сравнение не подтверждает 240 Гц или VRR. Архивы: `at1-native-scan-trace-18f0c79a193d4c88abe669884355efab/kept/out/scan-qa.zip`, `at1-native-scan-warm-trace-b9672677452f465c987a504f314c0042/kept/out/scan-qa.zip`.
