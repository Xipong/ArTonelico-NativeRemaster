# CPU, GPU и редкие задержки: текущие измерения и V15 baseline

## V16i: completed native-page cache — игровой A/B

В GPU owner добавлен один completed raw-page entry: ровно8192 aligned/nonwrapping bytes, representation `native_sample0`, compute-primary render owner. Reuse разрешён только после штатных flush/drain и проверки отсутствия pending work, с совпадением admission revision/lifecycle/resource/scale. Async hit создаёт независимый CPU snapshot в **существующем** pending slot и сохраняет exact serial/destination; map-error/null-range/late promotion/reset-load не сертифицируют stale bytes. Guest loop, FINISH/TRXDIR/DMA/VIF, raw shaders, разрешение и clock не обходятся и не упрощаются. `PS2_READBACK_PAGE_CACHE=0` возвращает baseline; unset/1 включает cache, прочие значения безопасно выключают его с однократной constant diagnostic.

Native V16i собран со свежими runtime objects и82source bindings, strict178-unit game archive reuse.97current source/test pins совпали;35CPU unittest methods PASS, отдельно7cache methods/48executable cases под ASan+UBSan PASS. Inherited external-GS fixture связан с настоящим widescreen owner и explicit unrelated pointer stub без ослабления прежних GS/GIF/FIFO/FINISH assertions; исходный linker failure сохранён исторически.

**Настоящий same-EXE off/default-on A/B:** DX12/WebGPU,1920×1080/internal4×,тот же HD pack,normal clock,5600EEframes,оба exit0/noAOT. Bounded profiler5399..5406 включён с обеих сторон; F9 snapshot5599 расположен **после** scored5300..5500 и не входит в эти числа.

| Метрика | Cache off | Default on |
|---|---:|---:|
| Logical EE readback / FINISH writes | 1120 / 1120 | 1120 / 1120 |
| Physical native page maps | 1120 | 284 |
| Physical mapped bytes | 9175040 | 2326528 |
| Async CPU-snapshot hits | 0 | 836 |
| Пять5401..5405 интервалов, wall total | 605.86 ms | 221.99 ms |
| Тот же cluster, wall max | 151.12 ms | 77.97 ms |
| Тот же cluster, process CPU total | 312.51 ms | 140.63 ms |
| Тот же cluster, >100ms / >33.33ms | 4 / 5 | 0 / 4 |
| Matched5300..5500 shapes | 5829 | 5829 |

Полные guest GS/register/DMA/GIF/VIF counter lines совпали,205196primitives/27532018544EEcycles с обеих сторон. RAM32MiB и SPR16KiB на5599 одинаковы; **SHA всего report.state также одинаков**, `65b581937eaaa8c62d6371da918b3d42682bb860cfab9ec0847effa7abf58759`. Финальный2560×1792RGB byte-identical, SHA `03c57f691993327868f99453fdf0f006805b18435993f50622c659a503d1c857`. Карты:0pagewrites/0erases. Actual284maps вместо идеальных280 из модели принимаются как консервативный результат, guards не ослаблялись ради счётчика.

Сумма раннего cluster в этой паре уменьшилась на63.36%, physical maps на74.64%. Это **одна profile-enabled matching пара**, не универсальный процент ускорения. Четыре интервала длиннее33.33ms/max77.97ms остаются; все freezes/стабильные60FPS/вся кампания этим не приняты. Nested stage wall intervals и process CPU не являются GPU time.

Evidence: `logs/agent-runs/at-v16i-cache-ab-fda9d5b2d7164d1ebd5dcfd1c72f6cbb/kept/out/{cache-ab-result.json,cache-ab-evidence.zip}`. Candidate EXE SHA `2e9c90fb4c80463b22dfacca86f42e2ec9504e544c90799b12f0ec2709d71b72`; source/check summary — `native-remaster-v16i-checks.json`.

## Остаточный readback: найден tiled-capture owner, ещё не ускорение

История выбора seam V16f–V16h; подтверждённый V16i результат приведён выше.

Source-bound анализ V16f установил guest owner `0x134420`, цикл `0x1344AC..0x134554`: 40×28 отдельных чтений по 16×16 PSMCT24. Настоящий AOT packet-builder и production range functions проверены CPU-моделью на 373 допустимых framebuffer bases. Один tile даёт 768 useful bytes/48 qwords, но `download_source` скачивает 8192 bytes. Вся поверхность: 1120 tiles, 840KiB useful payload, 8.75MiB суммарного staging, 140 уникальных страниц. В actual логах оба раза resolve1120/FINISH1120/GIFpath2packed1120; распределение этих вызовов по пяти frames не записано.

Single-submit fusion оставил 623.43 из прежних 668.85ms кластера. Поэтому лишний второй submit не подтверждается как главный остаточный фактор. Лучшая следующая гипотеза — 1120 сериализованных completion round-trips. Existing EE sampler устанавливает ожидание render owner, но не делит его на encoding/map/poll/packing/wake; отсутствие `[readback]` rows из-за порога10ms не доказывает быстрый map.

В V16h выполнен bounded probe `PS2_READBACK_PROFILE=5399:5406`: 24 rows, все EE/render/post terminal markers, пропусков/ошибок парсинга нет. Actual DX12/FHD4×/HD: 1120 reads = 280 sync + 840 async, 1120 queue submits; полезный payload 860160 bytes против 9175040 staging bytes. Фазы ниже — **вложенные wall intervals**, их нельзя складывать как CPU/GPU cost; `map_observed` — первое наблюдение готовности render owner, не GPU timestamp.

| Измеренная граница | Сумма wall, ms |
|---|---:|
| EE post → завершение ожидания | 591.6488 |
| Render source admission (включает sync path) | 275.8589 |
| Render exact-completion path (включает async wait) | 248.5408 |
| GPU submit wrapper | 187.3209 |
| Вложенный finish/QueueSubmit wrapper | 154.6650 |
| Sync map wait, 280 вызовов | 86.1626 |
| Async completion wait, 840 вызовов | 247.5499 |
| Вложенный pump/poll | 333.5740 |
| Packing полезных байтов | 2.1566 |
| Copy/unmap | 1.1066 |

Наблюдение локализует дорогую границу в повторных submit/map/poll/completion round-trips, а не в packing 16×16 payload. Оно **не** разделяет driver CPU, ожидание GPU и scheduling. Следующий кандидат — reuse только уже завершённой exact native 8192-byte page при доказанно неизменной owner revision, без prefetch и без вырезания guest loop. Модель одной записи даёт 280, а не 140 физических downloads; реальные invalidations могут увеличить число. Cache-кандидат и matching A/B готовятся отдельно, устранение рывков пока не заявлено.

Raw log: `logs/agent-runs/at-v16h-readback-stages-228f773fdcfc46508ac9f06397535c43/kept/out/native.log`, SHA256 `0bfcaa6836ae07b8b24754b16efcf10dcf0ff614f1c70f3595280c50308418d4`. Воспроизводимый разбор — `tools/inspect_readback_profile.py`; 6 offline tests PASS (completeness/partial/duplicate/malformed counters/ZIP member/no-overwrite). Summary: `logs/agent-runs/at-v16h-stage-analysis-19b3b6b41b874640b30e815b9b335296/kept/out/readback-stage-summary.json`.

Первоначальные source-модель и probe plan: `logs/agent-runs/at-readback-next-cause-final-fe657d96fd50426082e49d9ccff26426/kept/out/{report.md,facts.json,reproduce_cpu_sizes.py}`. Преждевременное чтение 140 pages или original-loop bypass **не внедрены**; FINISH/TRXDIR/DMA/VIF, due events, preemption/unwind и промежуточные writers/consumers должны оставаться штатными.


## V16f: resolve и readback-copy одним submit

Existing native sampler5399..5406 установил hidden local-to-host barrier:321/365wall samples на `gs::queue::wait ← gs::read_image ← dmac::start`. `wait_window` измеряет только `post_present`, поэтому его малое значение не исключало это ожидание. Не объявлять dispatch bucket вычислительной стоимостью AOT.

`gpu.cpp` теперь передаёт `ReadbackCopy` по значению и пишет copy после compute pass в тот же command encoder. Sync/async download выполняет один submit вместо resolve-submit + отдельного copy-submit. Empty-command tail и profile-submit поддержаны явно, `post::drain` остаётся до map; serial/busy/ready/fallback и отдельные read_state/CLUT/bench callers сохранены. Cache/depth/freshness/region/FIFO/register semantics не менялись. Старый g_submits не считал отдельные read_back copy submissions, поэтому по одному этому счётчику нельзя оценить экономию API calls.

CPU fake-WebGPU boundary:8tests/18fixture runs PASS; modes0/1/2,scale1/4,all QueueSubmit counts, nonzero offsets/full destination bytes, deferred map/poll, busy/wrong serial/map error→sync fallback и buffer retirement. Targeted final обычный+GCC ASan/UBSan PASS; это не GPU pixel acceptance. Receipts `at-dl-fusion-native-poll-73a4b784f5484e14b4b21d73f468f308` и `at-dl-fusion-native-poll-san-e442314d07f646ebb43a047155b465f3` под logs/agent-runs.

Actual normal-clock DX12/FHD4×/HD/IOP_LOAD1,5600frames,exit0/noAOT: оба исполнения205196primitives, identical end RGB SHA `03c57f691993327868f99453fdf0f006805b18435993f50622c659a503d1c857`. В matched5300–5500:5829shapes оба. Пять5401..5405 интервалов: V16e668.85ms/max167.43ms → V16f623.43ms/max154.75ms; >100ms5→4. Это одна измеренная пара, не гарантия устойчивого процента ускорения. Ранний cluster **не устранён**, нового quality/clock снижения нет. Candidate EXE SHA `30982f0f4392911029023482bb31ab4e27b488f06d4092fbc9f31da76cb29457`. Actual evidence: `logs/agent-runs/at-v16f-early-readback-c17a8457f07a4165bd282f933b67418e/kept/out/`.

## V16e: exclusive EE owner diagnostic

Добавлены `EeMeter/EeScope` в `runtime/src/load_stats.hpp`, live snapshots в `system.cpp::report_load` и scopes на native dispatch, due events, `kernel::handle_syscall`. Включение — существующий `PS2_IOP_LOAD=1`; обычный запуск не читает clock для этих scopes и не пишет новые load rows. Каждые100 EE frames `[load-ee]` показывает exclusive **wall milliseconds per frame**: dispatch/syscall/events/outside. Активный dispatch может жить через несколько vblanks: snapshot учитывает его уже сейчас, не ждёт destructor. Nested events/syscalls не считаются дважды; syscall bucket включает native guest callbacks, events — IOP/window/audio boundaries. Нельзя складывать эти buckets с прежними nested `[load-iop]` timers или считать их thread CPU/GPU time.

`tests/test_native_ee_load.py` и `native_ee_load_cpu.cpp`: **2 PASS**, Linux и настоящий Windows compiler/execution. В обеих платформах выполнены on/off, deterministic active snapshots, same-time snapshot, nested owner restore, same-owner nesting, exception unwind и exclusive conservation. Это проверка измерителя, **не** установление причины5401..5405. Новый Windows runtime V16e собран с81bound runtime files, строгим reuse неизменённого178-unit game archive и свежими runtime objects. Actual V16e private DX12/HD/FHD4×/normal-clock5600-frame diagnostic завершён exit0/noAOTmisses,205196primitives — столько же, сколько прежнийV16d. Получены56 `[load-ee]` rows. В5400–5500 dispatch8.315ms/frame против1.063 в5300–5400; events15.482 против20.582, syscall0.041ms/frame. Пять5401..5405 интервалов всё ещё668.85ms суммарно/max167.43ms, wait_window0.10ms. Первый bucket локализовал время внутри **EE dispatch**, а не syscall либо измеренного `post_present wait_window`; он сам по себе **не исключает другие render barriers**. Последующий existing native Windows sampler5399..5406 получил365 wall samples:321 на цепочке `gs::queue::wait → gs::read_image → dmac::start` (317 NtWaitForAlert +4 RtlWaitOnAddress),18 на `post_present`. Следовательно, доминирующая граница — synchronous GS local-to-host readback, скрытый внутри dispatch. Конкретная причина дорогого readback ещё исследуется; CPU-heavy AOT leaf этим не доказан. Sampler приостанавливает свой EE thread и меняет timing, это не performance score. Новый evidence: `logs/agent-runs/at-v16e-early-leaf-1c710e09e3594c6bb3d27ea57a0e5003/kept/out/profile-evidence.zip`. Это не repair/ускорение. Evidence `logs/agent-runs/at-v16e-ee-owner-c67c35d20d5743adaa568102b862d63c/kept/out/`; compact source/status — `native-remaster-v16e-checks.json`.

## V16.2 (runtime V16c): HD-shadow invalidation

**Результат игрового сравнения:** новый native EXE завершил тот же normal-clock WGPU/DX12/1920×1080/internal4×/HD маршрут на 28000 EE frames, exit0/no AOT misses. За весь маршрут число primitives одинаковое — 3062018; все периодические HD-counter records совпали, включая 103load/1320397draw/bad_dds0. Финальный RGB кадр2560×1792 побайтно одинаков, SHA256 `fc5da1605df1374c35bb880a8c243150e817eaf378ceedd7bbabe67c6fee2c46`.

| Измерение | V16b | V16c |
|---|---:|---:|
| VFX25000..25500,501refresh,371047primitives: wall p95 | 173.24 ms | 21.32 ms |
| Тот же диапазон: wall max | 195.93 ms | 33.50 ms |
| Тот же диапазон: >100ms | 30 | 0 |
| Тот же диапазон: process CPU total | 10655.22 ms | 6139.38 ms |
| Все27999интервалов: >100ms | 37 | 5 |
| Все27999интервалов: >33.33ms | 52 | 20 |
| Все27999интервалов: wall p95 | 18.97 ms | 18.71 ms |

Narrow25233..25294 даёт5976.71→1255.68ms wall, но разбивка primitives между EE bins там отличается198107/195100 из-за асинхронного owner. Поэтому основной matched-workload диапазон выше шире и имеет одинаковые371047primitives. Полный measured refresh interval480170.65→474382.55ms не включает pre-frame startup и не является unique-picture FPS.

Остались пять >100ms кадров5401..5405 (max172.67ms): `wait_window=0.02ms`, shapes87/0/0/0/0. Это иной ранний участок, не закрытый HD/VFX render-owner cluster; его причина не установлена. Обычный поздний26001..28000 участок сохраняетp95≈16.8ms без интервалов>33.33ms. Не заявляется полное устранение всех задержек или приёмка всей кампании.

Новый run: `logs/agent-runs/at-v16c-connected-play-73e237fa796e41a19cad9a5536c5ed46/kept/out/`. Воспроизводимое сравнение/остаточные строки: `logs/agent-runs/at-v16c-timing-final-c9e18ce8cb58491e8e9610195c02a682/kept/out/`; producer — `tools/compare_frame_timing.py`, nearest-rank percentiles, refusal controls для incomplete/nonfinite/duplicate/gapped logs. Native EXE SHA256 `ca93a62cd8eea2124d59722419af56a0f1efe29b32806d5dbf427d8f5d5a932b`.

### Диагностика и CPU-контроль

V16.1 уже исправляет независимые surface-selection и cap-after-acquire дефекты; native cap30 control дал 600 EE frames за ~10.27 s вместо 298.60 s. Связанный V16b/HD/1920×1080/internal4×/normal-clock прогон на 28000 frames оставил VFX-кластер 25233..25294: 62 refresh, 5.977 s wall, 6.250 s process CPU, 5.663 s `wait_window`, 198107 primitives, 30 интервалов >100 ms. Эти показатели локализуют ожидание render owner, а не измеряют GPU time.

Проверяется конкретный CPU-путь `flush_batch → hd_written → Consumer::invalidate`: старый consumer на каждый batch сканировал/обнулял весь объявленный диапазон, даже если word masks уже нулевые. Кандидат хранит точное количество непустых word masks на физических страницах 8 KiB и пропускает уже неизвестные страницы. При реальном изменении сохраняются прежние целиком-word invalidation, ring wrap, global revision и неизвестность GPU-written source; overflow округления `UINT64_MAX` исправлен.

На одном Linux/Clang `-O2` CPU-стенде, actual production consumer, по 3000 вызовов, медиана трёх замеров:

| Сценарий | До, ms | Кандидат, ms |
|---|---:|---:|
| Уже неизвестный surface, диапазон 2 MiB | 1050.703249 | 0.932615 |
| Известная текстура вне этого surface | 1040.543089 | 0.939746 |
| Upload 64 words перед каждой surface write | 1051.889927 | 5.655752 |
| Уже неизвестный диапазон через конец VRAM | 4.022750 | 0.013001 |

Это стоимость CPU-функции, не игровой FPS. Полные samples и SHA-bound source snapshots: `logs/agent-runs/at-hd-invalidate-before-e76a99cb6a2e457f9dc4eb70b714acc5/kept/out/` и `at-hd-invalidate-after-27b8e8c2df78428faf6b21e7dbe8151c/kept/out/`.

Regression сначала отказал на настоящем stale-source bug при endpoint overflow. После исправления: native HD CPU 6 tests PASS/1 optional supplied-pack intake skipped; отдельный GCC13 ASan+UBSan range/copy/reset test PASS для всех пяти indexed formats. Exact keys, исторические CLUT, partial masks, положительный/отрицательный memo и no-pack пути сохранены. Portable Clang18 здесь не содержит sanitizer libraries; проверка использовала уже установленный GCC13/libasan, без установки инструментов.

Windows-кандидат V16c и игровой маршрут завершены; измеренный результат и оставшиеся пики приведены выше. Разрешение, internal scale, pack, эффекты, presentation cap и execution clock не снижались.

## Исторический V15: результат исходного исследования

Нового подтверждённого ускорения runtime **нет**. Реальная регрессия обычных
кадров V14→V15 находится главным образом в ожидании render/window owner, а не
в VU interpreter или аудио limiter. Точный исполняющий hotspot этой регрессии
пока не установлен. Ни качество, ни эффекты, ни production game speed не менялись;
`runtime/src` в этой работе не редактировался.

Единственный новый native-профиль завершил 28000 refreshes штатно, но получил
**SDL presentation fallback**, в отличие от настоящих пользовательских логов и
прежнего V15 QA. Он не годится как профиль производительности пользовательского
WebGPU surface route и намеренно оставлен **blocked**, не GREEN. Второй запуск
игры для исправления результата не делался.

## Реальные V15 PLAYER logs (только чтение)

Каталог: `C:/Users/Cosmi/Downloads/ps-2-c-00000-ar-tonelico-sekai-no-owari-de-utai-tsuzukeru-shoujo-japan-ps-2-classic/ArTonelico-DESKTOP-RU-NATIVE-UX-v15-PLAYER/user-data/logs/`.

Использованы launcher-копии; соответствующие `ps2run_...` не суммировались как
отдельные запуски. Во всех четырёх — `[window] presenting through WebGPU`,
FHD 1920×1080/internal4×, RX6800XT/Vulkan, без HD pack, штатное закрытие окна.

| Launcher PID в имени лога | Refresh / новые картинки | Gaps ≥4 refresh | Shaders | Пустая audio queue |
|---|---:|---:|---:|---:|
| 21912 | 3044 / 1331 | 4 | 2366 ms | 0 |
| 40172 | 14146 / 12813 | 40 | 17 ms | 3, суммарно ~0.53 s |
| 9944 | 2923 / 1935 | 13 | 16 ms | 3, суммарно ~0.45 s |
| 39984 | 12424 / 11614 | 30 | 16 ms | 2, суммарно ~0.39 s |

У последнего: 2119275 CLUT requests / 1354116 safe reuses; 13536 GPU submits,
20827 raster, 12416 display dispatches. GPU действительно исполняет графический
путь: низкий sampled GPU-busy indicator не доказывает отсутствия GPU work.
Заголовочный CPU 100% — процессорное время **одного** логического ядра;
на 16 logical processors это не 100% всей машины. GPU-busy — sampled estimate,
не авторитетная загрузка всех engines.

Данные подтверждают отдельные провалы звуковой очереди и picture cadence gaps,
но не дают их monotonic wall time, thread CPU или GS/VU стадий. Не все gaps —
зависание: FMV имеет собственную частоту картинки. Отношение refresh/audio
interval не использовалось как wall FPS или startup latency. Warm shaders за
16–17 ms не объясняют поздние игровые задержки; cold shader startup — отдельная
измеренная стоимость. Сохраняется прежняя граница: `[pace] ... off` не означает
отключённый host clock limiter.

## Сопоставимые старые записи: обычные кадры, не replay

Источники относительно `/home/xipong/agent-work-main/logs/agent-runs/`:

- V14: `at-vfx-fhd4x-baseline-5798d2fa08ec4d6ab2429657bc6978ac/kept/out/vfx-evidence.zip`.
- V15: `at-ux15-smoke-40b7b652d7554e3d90ffa431a5b57611/kept/out/qa-evidence.zip`,
  вложение `FHD-noHD/probe-evidence.zip`.

Оба: actual WebGPU surface, FHD/internal4×, no-HD, один ISO/маршрут кнопок,
**unpaced throughput diagnostic**. Диапазон 2..26000 исключает позднюю
инъекцию GPU replay. UX/localization sources между версиями различаются;
это близкий сценарий, не изолированный single-variable A/B и не pixel-identical
workload. Число primitives отличается на 3 из ~2.55 млн (асинхронная граница
счётчиков), поэтому равенство всех guest events из таблицы не выводится.

| Frames 2..26000, 25999 интервалов | V14 | V15 |
|---|---:|---:|
| Wall median | 3.54 ms | 5.88 ms |
| Wall p95 | 7.711 ms | 16.011 ms |
| Wall mean | 3.922 ms | 7.229 ms |
| Process CPU mean, сумма потоков | 4.465 ms | 6.016 ms |
| EE wait_window mean | 1.992 ms | 5.224 ms |
| wait_sound mean | <0.001 ms | <0.001 ms |
| VU interpreted calls | 0 | 0 |
| Wall >33.33 ms | 6 | 45 |
| Primitives | 2553878 | 2553875 |

Изменение wall mean +3.306 ms; wait_window +3.232 ms. Это локализует
критическую границу на downstream render/window/presentation, **не** отделяет
CPU GS/tile building, queue backpressure, scheduler и driver wait.
Process CPU (+1.550 ms) — сумма потоков, её нельзя вычитать из wall и называть
остаток GPU time. `wait_sound` в общем случае включает pacing/menu hold;
нулевое значение здесь относится только к данным unpaced recordings.

Особенно показателен диапазон 15000..26000: wait_window 2.174→6.494 ms;
wall median 3.50→6.68 ms; p95 5.24→17.57 ms; VU interpreter по-прежнему 0.
Из этого не следует, что AOT EE вообще бесплатен или что весь порт GPU-bound.

### Отдельный VFX replay

V14 `at-vfx-frame27380-3646843f2ad04af295b02ded5bdd4165/kept/out/vfx-evidence.zip`
против того же V15 QA: 3807→15 commands, 1902→6 CLUT, everything
19.264→11.602 ms. Raw VRAM hash `246ef8a310bdeb81`→`4623c19a30bdeb81`;
новые UX/text меняют изображение. Это не полное pixel-equivalence свидетельство
и не общее увеличение FPS. Ablation timings неаддитивны; например,
`without decode` при decode=0 всё равно меняется. Повторный tiny-submit wait
200→5504 us показывает нестабильность такого диагностического измерения,
а не установленный production stall.

## Один новый private native профиль: полезные наблюдения и отказ

Фиксированный EXE V15b SHA256:
`c87396cbc30bf8a33ba5203ad48f19fa368f2f4ab1f5a200634f5b1e3bc4587d`.
SHA совпал с установленным пользовательским EXE и старым V15 QA.
Новая карта, private non-input Win32 desktop, без SwitchDesktop/focus/input
на пользовательском desktop. Native exit=0, 28000 frames, misses=[];
probe exit=2 из-за actual `[window] presenting through SDL`.
Снимок 2560×1792 соответствует internal4×, не выходному client size.

Прогон был unpaced исключительно для сопоставления throughput-сценария;
это не production game-speed/audio acceptance. Включены существующие
PS2_FRAME_LOG, PS2_PRESENT_LOG, PS2_HITCH_LOG=30, PS2_GPU_WGPU_TIME=2000,
PS2_VU_TIME и поздний existing EE sampler с frame26000. Дополнительный
bounded RIP sampler обслуживал только потоки **этого** собственного процесса;
он занял 18.7 s и сам меняет scheduling/timing. Поэтому даже внутри fallback
наблюдения sampler нельзя выдавать за точный A/B score.

34 двухсекундных CPU samples: process median 120.375% одного ядра (~7.52%
машины); busy thread median 96.08%, EE 21.28%, VU/GIF worker 1.52% по
ненулевым top-thread samples. У четырёх потоков снято по1200 RIP samples:
renderer — 199 в `gs::copy_frame`,117 в `tiles::Builder::finish`,61 в
`Builder::add`; EE —898 в wait syscall; VU —1200 в wait syscall. Дизассемблер
подтвердил copy_frame samples именно в цикле копирования previous frame.
Это объясняет CPU-heavy **fallback run**, но не пользовательский WebGPU run.

Existing EE sampler, только frames26000..28000:1894 samples;27.2% queue wait
с caller `gs::post_present`,20.3% `iop::execute`. Это wall samples, не доли
CPU всей игры. Строки wgpu-time показывают в fallback значительную own-CPU
работу (например10.01ms thread CPU,0.305ms wgpu CPU,9.70ms own на одном
2000-vblank block); сюда входит SDL/copy path. Не переносить эти числа на
нормальный presentation path.

Точная причина surface-attach refusal этим бинарником не напечатана.
`gpu::attach_surface` имеет несколько одинаковых false-выходов (неверный
owner/mode/target, CreateSurface, capabilities); `host::attach_gpu` — ещё SDL
WMinfo gate. Native PS2_/SDL_ environment контроль не нашёл принудительного
SDL override. Private desktop / surface capabilities остаются гипотезой,
не установленной причиной. Native процесс завершён штатно; проверка exact
owned PID после завершения показала отсутствие процесса. Пользовательские
процессы не открывались/не закрывались.

## Evidence, тест и следующий конкретный gate

- Новый профиль: `logs/agent-runs/at1-perf-v15-3268eb5898184041a65e0d6360fb2349/kept/out/profile-evidence.zip`.
- Offline summary + hashes: `logs/agent-runs/at1-perf-evidence-3649537b654b4fdbab37178a5f51da4d/kept/out/measurements.json`.
  Рядом `analysis-evidence.zip`: воспроизводимые diagnostic sources и raw
  own-PID sample. Это исследовательские helpers, не новый runtime profiler.
- `tests/test_v15_profile_route_gate.py`: **2 PASS**, реальный `probe_native.main`
  с fake native launcher. Vulkan adapter + валидный capture + native exit0
  при SDL route остаётся blocked; WebGPU route проходит. Игра тестом не
  запускается. Existing refusal не изменён; тест защищает интерпретацию evidence.

После общего compiler handoff родителю нужен **один** сопоставимый surface
профиль, а не blessing старого build-cache. Сохранить ISO/key script/text/font,
новые карты,1920×1080/internal4×,эффекты, одинаковые pacing/cache conditions.
Сначала контролировать actual `[window] presenting through WebGPU` и surface
mode; при SDL остановить только собственное окно и пометить case blocked,
не продолжать28k frames ради ложного числа. Для unresolved stages добавить
**существующий** `PS2_HITCH_PICTURES=<owned absolute path>` вместе с
`PS2_HITCH_LOG=30`, `PS2_FRAME_LOG`, `PS2_PRESENT_LOG=1` и
`PS2_GPU_WGPU_TIME=2000`. Без GPU replay в score window. Late EE sampler и
отдельный короткий render-owner sample — только diagnostic, не основной
A/B score. Сравнивать одни frame ranges, shape/picture predicate и CPU/window
wait; не FPS из audio interval. При необходимости whole-runtime A/B — два
связанных source snapshots, не подмена объекта в frozen release.

Новый runtime performance patch пока не обоснован: полученный профиль
не воспроизвёл пользовательский presentation path. Не менять разрешение,
эффекты, общий game clock, FPS cap или GPU-busy косметику для сокрытия этого
пробела. Residual blocker — actual surface-profile и owner-level call stacks
поздней регрессии; короткий opening/battle не сертифицирует всю кампанию.
