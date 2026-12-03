# Тайминг: симуляция, источник, движение и показ

`fps_limit` ограничивает **показы**, `interpolation_hz` выбирает сетку промежуточных поз. Ни одна настройка не задаёт частоту EE/VU или игровых событий. [Настройки видео](video.md) · [Точный захват](native-present-capture.md) · [Карта проекта](../../PROJECT_MAP.md).

## Текущий контракт

| Граница | Канонический код | Что подтверждает переход |
| --- | --- | --- |
| Игровой тик → исходный кадр | [`host/window.cpp`](../../../upstream/runtime/host/window.cpp): `pace`, `service_gpu_presentation`; [`simulation_clock.hpp`](../../../upstream/runtime/host/simulation_clock.hpp), [`presentation.hpp`](../../../upstream/runtime/host/presentation.hpp): `SourceEdge`, `Boundary` | Токен исходной картинки и отдельное разрешение её показа. `pace` сохраняет фазу при обычном опоздании, исключает ранний unsigned underflow и сбрасывает долг после двух пропущенных периодов. Аудиоуправление, starvation ceiling и `PS2_NO_LIMIT` независимы от FPS вывода. |
| Команды → GPU | [`gpu.cpp`](../../../upstream/runtime/runtime/src/render/gpu/gpu.cpp): `post`, `LiveSubmissions`, `seal_pc_scene` | CPU handoff освобождает владельца, не GPU-кредит. Префикс освобождается по индексу завершения, который HAL наблюдает при существующих poll/wait; повторного кольца callbacks у рендерера нет. Штатно до двух отправок, при точном захвате — одна. Буферы и attachments удерживаются до последнего читателя. |
| Исходный кадр → SDL/Vulkan | `gpu.cpp`: `present`, `present_scheduled_picture`, `present_retained` | `Boundary` проверяется до acquire. Первый успешный Present подтверждает исходный токен. Вытеснение, отказ и обработанная потеря устройства возвращают отрицательный ACK. Удержанная картинка получает одну попытку с исходным токеном. При интерполяции следующий оригинал получает приоритет на своём дедлайне. При совпадающем с EE лимите и выключенной интерполяции Windows использует исходные токены из ограниченной очереди по порядку. |
| Известная пара → новая поза | [`hwdraw.cpp`](../../../upstream/runtime/runtime/src/render/gpu/hwdraw.cpp): `seal_motion`, `OrderedSceneFrame`; [`scene_motion_output.hpp`](../../../upstream/runtime/runtime/src/render/gpu/scene_motion_output.hpp); [`motion_presenter.cpp`](../../../upstream/runtime/engine/motion_presenter.cpp); `gpu.cpp::present_motion` | Неизменяемый цвет исходников, подтверждённое соответствие и два точных исходных токена. До трёх переиспользуемых выходных комплектов цвета и глубины с индексами записи и последнего чтения. Если этот draw — единственная незавершённая отправка, blit может идти за ним в той же очереди без ожидания CPU callback; это не помечает draw завершённым. Успешная необязательная поза не создаёт source или pointer ACK. |

Повтор — blit ранее удержанного изображения с теми же исходными DAR,
полями и параметрами; меняются только размеры назначения и настройки
вида окна. Он не отправляет следующий GS batch и не продвигает историю
полей. Предыдущее поле должно быть соседним и действительно показанным
как поле: progressive fallback, повтор того же токена, пропуск и rewind
не продолжают историю. При `PS2_ONE_THREAD`, `PS2_TIME` или `--frames-dir`
остаётся source-bound показ.

EE публикует [`scene_source::Frame`](../../../upstream/runtime/runtime/include/at1_scene_source.hpp) после упорядоченных команд своего исходного тика. Токен, эпоха и время EE принадлежат источнику. Отдельный снимок `DisplayPicture` несёт выбранный [`SurfaceId`](native-display-resources.md) и размер изображения в исходных координатах. Рендерер копирует маркер и снимок из FIFO, возвращает транспортный слот и запечатывает принятое изображение. EE продолжает следующий тик, когда в FIFO осталось не больше двух источников. Операции readback и состояния используют свои упорядоченные границы. Квитанция указателя относится к фактическому показу.

<a id="ordered-model-motion-admission"></a>
## Допуск упорядоченной нативной сцены

`seal_motion` сохраняет цвет исходника, порядок его действий и точные lease входных текстур. Выборка восстанавливает глубину из начала исходного прохода и его записей. Поздняя запись другого банка в общий Z не требует копирования готовой глубины. Камера, layout, generation, материал, topology, разрывы и исходные идентификаторы проверяются на границе их владельца. Частично удержанный слой сам по себе не удостоверяет полный кадр.

`OrderedSceneFrame` хранит упорядоченные ссылки на постоянные world resources и подготовленные recordings эффектов. Исходный кадр и все выборки используют одинаковые локальные vertex/index buffers и image leases. Пара связывает состояние одинаковых экземпляров; выборка обновляет камеру, model/billboard/bone transforms, свет, материал и параметры эффектов. Подготовки пары экранных vertex streams больше нет. Неизменившийся ресурс не загружается заново, а повтор той же выборки не отправляет uniforms. UI, transfers и операции поверхностей сохраняются на своих местах. Игровой picking по-прежнему использует собственную исходную матрицу и ACK показанного источника.

[`renderer.cpp`](../../../upstream/runtime/runtime/src/render/renderer.cpp) фиксирует время EE при публикации исходного маркера. `MotionSource` хранит его вместе с эпохой исходника, отдельно от дедлайна и времени отправки GPU. [`scene_motion.cpp`](../../../upstream/runtime/engine/scene_motion.cpp) переводит выбранный существующим планировщиком момент окна в авторский интервал A/B. Фаза не зависит от номера draw, ACK или скорости GPU.

На номинальной сетке 60→240 возможно до трёх промежуточных поз, а на 60→360 — до пяти. 120/144/165/200 используют ту же выборку времени; cap и сроки исходников могут исключить часть слотов, в том числе на некратной сетке. Режим ограниченной пары предлагает не более одной позы в свободном интервале. Если исходный дедлайн наступил, новый источник важнее; не продлевайте его ради GPU-записи или показа промежуточного. При разрыве, reset/load, resize, меню, просрочке или отказе acquire/ресурса сохраняется корректный исходный путь. Пропущенные интервалы не догоняются.
Если в непрерывной сцене не удалось сохранить рецепт, её точный оригинал
остаётся в очереди до своего срока. Это не даёт ему обогнать предыдущие
оригиналы и не допускает выборку через неподтверждённую позу. Пул начала
рисования вмещает очередь исходников и текущую пару в пределах 224 МиБ
фактически выделенных плоскостей. Плоскость с известным значением глубины восстанавливается очисткой.

Если последовательные транспортные токены используют ту же неизменяемую текстуру мира, пара может пересечь подтверждённую цепочку. Владельцы сцены и окна проверяют каждый tick: lease, непосредственного предшественника, время EE, эпоху и размеры холста. Допускаются до двух удержанных тиков в пределах трёх номинальных периодов 60 Гц (50 мс с округлением наносекунд). Пропущенная квитанция разрывает пару. В интервале 30→360 возможно до одиннадцати поз, а с двумя удержанными тиками — до семнадцати; реальный бюджет ограничен дедлайнами. С дедлайна каждого удержанного тика используется его HUD. Успешный показ подтверждает только соответствующий оконный слой в порядке FIFO. Исходный токен мира снимается с отрицательным ACK, поскольку на экране была новая поза.

Номера слотов хранятся отдельно от трёх комплектов цвета и глубины. Запись, worker и последний показанный комплект удерживаются до своего завершения. Новая запись получает свободный комплект после последнего подтверждённого GPU-читателя.

Окно `[deadline, expires)` использует `steady_clock`. После acquire допуск
проверяется снова. При просрочке drawable можно закрыть последним точно
показанным изображением пары без новой квитанции.

Нативный Vulkan выполняет scene submission и presentation отдельными шагами.
Оконный владелец повторно проверяет срок, fences обоих исходников и свободный
GPU-кредит перед отправкой подготовленной позы. Запись optional motion остаётся
подчинённой дедлайну следующего оригинала и измеренной стоимости подготовки.

## Команды Vulkan и владение swapchain

[`commands/recording.rs`](../../../native/hal/src/commands/recording.rs)
записывает native command buffer на публичный encoder. Первое использование
ресурса согласуется с последним реально отправленным состоянием в
[`commands/queue.rs`](../../../native/hal/src/commands/queue.rs), поэтому порядок
записи не обязан совпадать с порядком отправки. Локальные зависимости используют
Synchronization2; render-проход начинает dynamic rendering после сбора
используемых ресурсов и при необходимости продолжает проход после барьера.
Compute-проходы ставят барьеры между зависимыми dispatch. `vkQueueSubmit2`
сигнализирует timeline, который удерживает command pools, ресурсы и upload pages
до завершения соответствующей отправки. В обычном кадре нет `vkQueueWaitIdle`.

[`wsi.rs`](../../../native/hal/src/wsi.rs) отдельно владеет acquire semaphore
каждого frame slot и present semaphore каждого swapchain image. Повторное
использование acquire разрешено после timeline отправки, которая его ожидала.
При наличии `VK_KHR_swapchain_maintenance1` либо `VK_EXT_swapchain_maintenance1`
presentation resources освобождаются по present fences. Без расширения
поколение удерживается до завершения ожидания acquire ранее показанного
изображения следующего поколения; повторный resize переносит это условие
на следующий живой swapchain. Одно завершение scene timeline без такого
ожидания не доказывает завершение presentation. Максимальная задержка
ограничивает число занятых frame slots. Отказ от полученного drawable
использует release swapchain image при наличии maintenance1, иначе завершает
необходимый layout transition и возвращает изображение через обычный present.
Обычный кадр не получает ожидания всей очереди.

`Outdated` и `SurfaceLost` возвращают отрицательный ACK исходному токену и
передают восстановление оконному владельцу. Resize и восстановление завершают
необходимые старые операции до смены поколения swapchain. Нулевой drawable
возвращает `Occluded`. Представление старого поколения может жить дольше
публичной поверхности: поколение удерживает исходную native surface и ресурсы.

Finish, queue submit и SurfacePresent измеряются отдельно. Timeline completion
означает завершение GPU-команд, а maintenance1 present fence разрешает безопасно
освободить presentation resources. Без maintenance1 при окончательном teardown,
когда больше не будет acquire следующего поколения, используется обычное
ожидание очереди; базовый WSI не предоставляет отдельного present fence для
этого случая. Ни один из этих сигналов не является подтверждением физического
показа на мониторе; для этого нужна атрибуция display-событий.

<a id="avoid-duplicate-scanout-on-a-sealed-native-scene"></a>
## Повтор и смена владельца

`window.cpp` будит оконного владельца по render-ready/source edge. При
штатном многопоточном Windows-пути с игровым таймером подготовка может
начаться до `pace()`, но `SourceEdge` закрывает acquire для этого токена;
`ee-source-edge` заканчивается при открытии границы, а не пробуждении окна.
Без интерполяции новое изображение проверяется и до следующего GS-задания.
При совпадении лимита с номинальной частотой EE точный нативный оригинал
использует дедлайн игрового таймера с его коррекцией по звуку. Даже
после позднего допуска или закрытия меню каждый оригинал сохраняет свой
дедлайн. Обычный показ после оригинала ждёт полный период лимита.
Неизменяемые картинки хранятся в ограниченной очереди в порядке токенов.
Потеря эпохи или исчерпание резерва завершает ожидание с отрицательным ACK.
Видимый источник без midpoint откладывает idle repeat на 34 мс; новая картинка, retry и redraw
обходят только эту задержку. Повтор уступает занятому worker и оставляет
резерв GPU-кредита исходнику; после handoff классифицируется повторно.

Закрытый cap проверяется до acquire. В исходном `gpu::present` точный
токен регистрируется до ожидания старейшего fence, но drawable берётся
только после допуска. Терминальная потеря устройства в этом ожидании
возвращает отрицательный ACK именно активному токену. Сбой внутри C API,
не вернувший управление, не даёт C++ выдать квитанцию. После успешной
подачи действует `SurfacePresent → release → completion poll`: точный
индекс завершённого blit освобождает кредит даже при непустой очереди, без source ACK.
Hide/restore, меню, reset/load и shutdown не воскрешают квитанции.

Запланированный оригинал Windows Vulkan/FIFO может ожидать drawable
на отдельном потоке. Если оригинал идёт по тактам исходной частоты,
оконный владелец подтверждает его допуск до запуска захвата.
Запрос сохраняет срок и эпоху этого такта вместе с токеном и версией
картинки. Когда drawable готов, тот же оригинал завершает свой такт,
а срок следующего исходника остаётся на его собственном simulation clock. До завершения запроса обработчик читает обычные
задания из render-очереди до следующего маркера исходника. Дополнительных
GPU-кредитов или мест для кадров нет. Готовый drawable будит оконного
владельца. Он проверяет токен, лимит и доступный кредит, а квитанцию
выдаёт после Present. Resize и сброс освобождают полученный drawable
до смены поверхности. Если оригинал совпадает по версии и сроку с
исходником текущей пары, проверенным удержанным кадром или ожидающим
рендер-подтверждением движения, оконный владелец сам получает drawable.
Квитанция такого оригинала не ждёт дополнительного оборота очереди, от
которого зависела бы публикация следующей позы. Захват точного кадра
также использует синхронный допуск.

Приватный режим `AT1_VULKAN_SOURCE_LEAD_QA=1` использует один ранний
срок и для допуска, и для существующего acquire worker. Максимальное
опережение — четверть исходного периода, не константа монитора. Только
полностью запечатанный оригинал с подтверждённым clock-only ожиданием
EE, свободным кредитом, совпадающим токеном и без интерполяции, очереди
старых оригиналов, overlay или захвата может использовать этот срок.
Сам EE по-прежнему ждёт и снимает свой gate. Если ранний acquire
завершился после естественного срока при ещё закрытом gate, drawable
ждёт его открытия. В штатном режиме срок исходника не сдвигается:
Independent Flip и Composed Flip дали разнонаправленные результаты.
Отдельное опережающее получение drawable из архивного #257 не добавляется.

<a id="mixed-native-scene-submission-and-terminal-surface-errors"></a>
## Как снимать время

1. Зафиксируйте baseline/candidate SHA, фактический backend и present mode, профиль сборки, источник данных, ввод, cap, масштаб и разрешение. Для сравнения ревизий используйте Vulkan в обеих сборках. Для QHD/100% и QHD/125% повторяйте один маршрут; 1280×800/100% на десктопе — ориентир, не проверка Steam Deck. Точные pixel captures и прогон скорости — разные запуски.
2. [`tools/probe_portable.py`](../../../tools/probe_portable.py) `--frame-timing` измеряет интервалы EE в обычном режиме. [`compare_frame_timing.py`](../../../tools/compare_frame_timing.py) с `--range FIRST:LAST --source-acks --motion-presents` отдельно считает оригиналы, успешные новые позы, интервалы и 1%/0,1% low по новым показам. `AT1_SOURCE_ACK_ROUTE=1` пишет полные журналы исходных ACK и показанных поз при выходе. `AT1_MOTION_PRESENT_TRACE=FIRST:LAST` добавляет диагностику подготовки в выбранном диапазоне. Повторы, готовые слоты и GPU submissions не считаются новыми позами. Для исходных ACK `--source-acks --require-source-budget --range FIRST:LAST` требует полноты, P99 ≤20 мс и медиану ≤25 мс; код 1 означает отказ кандидата.
   Для цели «ни одного пика» используйте `--strict-20ms` с этими же `--source-acks` и `--range`. Даже при хорошем P99 один интервал выше 20 мс делает приёмку красной; отсутствующие исходные ACK по-прежнему не проходят.
   Для строгого порога (например, **<19 мс**) при обычном запуске включите `AT1_SOURCE_ACK_ROUTE=1`, затем сравните:

   ```sh
   python tools/compare_frame_timing.py --source-acks --strict-route-ms 19 --route-range 8:34924 \
     --before A.zip --after B.zip --output result.json
   ```

   Для **<18 мс** есть `--strict-18ms`. Журнал хранит до 36 000 успешных показов новых исходников и выгружается при завершении оконного владельца. Диапазон задаётся заранее; пропуск, повтор токена, неполный журнал или интервал, равный порогу, — отказ. Захваты и детальные фазовые трассы запускайте отдельно. `AT1_SOURCE_ACK_WINDOW=30320:30570,34820:34920` выбирает до восьми непересекающихся возрастающих окон, суммарно до 4096 исходных токенов; не смешивайте интервалы из этого журнала с полным маршрутом.
3. `[present-settings]` сообщает запрошенный cap, запрошенную и разрешённую cap частоту поз, а также режим рабочего стола по SDL. `[window-stats]` даёт tail **успешных вызовов приложения** по `recent_intervals`, не GPU completion или scanout. Для проверки узкого места `AT1_RENDER_TAIL_TRACE=FIRST:LAST` связывает публикацию EE в render-очередь, запись команд, submit, fence, acquire и Present на одной монотонной шкале. `AT1_GPU_LIVE_TRACE_MS` дополнительно отделяет `Finish` от `Submit` и surface. Вложенное время не складывайте. Для `--route-phases` записывайте ограниченные CPU-фазы отдельно (`AT1_GPU_LIVE_TRACE_MS=5` и `AT1_HOST_PRESENT_TAIL=1` вместе с `AT1_SOURCE_ACK_ROUTE=1`). Анализатор объединяет пересечения с худшими ACK-интервалами, не суммирует вложенные ожидания; отсутствие записи — не нулевая стоимость и не GPU timestamp. `--hitch-ms` может изменить подачу, поэтому не годится для обычного A/B.

   Для измерения GPU используйте отдельный запуск с `--pipeline-timing gpu`. HAL связывает отметки с индексами отправок и читает результаты после завершения прогона. Заголовок игрового окна показывает EE и Present, время CPU, память и очередь аудио.

4. Для физического вывода атрибутируйте точный PID и swapchain. [`compare_source_scanout.py`](../../../tools/compare_source_scanout.py) сопоставляет точные QPC-квитанции, а не соседние строки. Без Display событий на неактивном рабочем столе нет измерения физического вывода. При отдельной проверке VRR сопоставьте scanline и ETW IRQ одного выхода; PresentMon сам по себе этого не устанавливает.

<a id="native-density-125-timing"></a>
### Тяжёлый маршрут с волнами, QHD/125%

Из корня проекта, с абсолютными `PLAYER`, `GAME_DATA` и `QA_PACK` (совместимый локальный ресурсный пакет; не входит в SOURCE), в [новых рабочих каталогах](../../../SOURCE-BUILD.md#рабочие-каталоги):

```bash
AT1_TAPS=()
while IFS= read -r tap; do AT1_TAPS+=(--press "$tap"); done < tests/fixtures/opening-wave-inputs.txt
python -B tools/probe_portable.py --route --root "$PLAYER" --game-data "$GAME_DATA" \
  --resource-pack "$QA_PACK" \
  --width 2560 --height 1440 --render-percent 125 --widescreen 1 \
  --fps-limit 240 --present-mode fifo --frame-latency 0 --frames 31000 --timeout 1040 \
  --frame-timing --real-audio "${AT1_TAPS[@]}"
```

Окно волн — EE `27300:27400`, не всё время кампании. Отдельно сравните исходники, интервалы P50/P95/P99/max и аудио. Для воспроизведения изображения замените `--frame-timing --real-audio` на выбранные `--present-frame`; для реально показанной позы вместо этих флагов используйте `--interpolation-hz 240 --qa-motion-witness FIRST,LAST` и храните изображения приватно. Агрегат `[motion-output] interior` считает успешные Present, `paired` и `draw_submitted` не являются показом.

<a id="same-windows-executable-fxc-versus-app-local-dxc"></a>
### Устройство и очередь

Берите фактические GPU, Vulkan API и версию драйвера из PLAYER log. Сравнение swapchain buffering не измеряет лимит `LiveSubmissions`. Для A/B на одном PLAYER установите `AT1_GPU_SUBMISSION_DEPTH_QA=2`, `3` или `4` в дочернем процессе; проверьте значение в `[gpu] live submission limit`. Штатное значение остаётся 2, точный захват — 1. [`test_live_submission_depth_wgpu.py`](../../../tests/test_live_submission_depth_wgpu.py) проверяет одну сборку с разными кредитами; [`test_native_resource_runtime.py`](../../../tests/rendering/resources/test_native_resource_runtime.py) проверяет упорядоченное наследование CLUT при обороте слотов. Offscreen не измеряет задержку ввода или выигрыш в кампании.

Нативный HAL использует [свою политику памяти](../native-render-ownership.md#нативный-vulkan-hal) с раздельными пулами buffers/images и ограниченными размерами блоков. На синхронном Vulkan-пути без интерполяции и захвата готовится и записывается сцена до ожидания submission credit; кредит по-прежнему проверяется перед submit. `AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA=0` отключает это перекрытие для сравнения. Эти настройки не увеличивают глубину очереди и не меняют частоту EE.

### Полный конвейер PLAYER

Соберите обе ревизии с поддержкой `AT1_HAL_QUEUE_TIMING` и зафиксируйте их SHA. В обычном прогоне Windows измеряет суммарное CPU-время процесса, а журнал отмечает успешные показы исходников. Отдельный GPU-прогон ставит HAL timestamp до первого и после последнего списка каждой отправки, включая загрузки, барьеры, рисование и переход к показу. Чтение timestamp выполняется при завершении. Сумма интервалов характеризует очередь GPU, физическая развёртка требует отдельного измерения.

Из корня checkout задайте абсолютные `BEFORE`, `AFTER`, `GAME_DATA`, `JAPANESE_PACK`. Создайте каталог `RESULTS` вне Git. Пример сохраняет все четыре архива одного повторения на Vulkan. Чередуйте порядок baseline/candidate между повторениями.

```bash
set -e
backend=vulkan
for mode in cpu gpu; do
  for side in before after; do
    if [ "$side" = before ]; then player=$BEFORE; else player=$AFTER; fi
    task="at1-pipeline-$backend-$mode-$side"
    AT1_WORK="$RESULTS/$task"
    mkdir "$AT1_WORK" "$AT1_WORK/run" "$AT1_WORK/obj" "$AT1_WORK/out"
    AGENT_RUN_DIR="$AT1_WORK/run" AGENT_OBJ_DIR="$AT1_WORK/obj" AGENT_OUT_DIR="$AT1_WORK/out" \
      python -B tools/probe_portable.py --root "$player" --game-data "$GAME_DATA" \
        --resource-pack "$JAPANESE_PACK" --pipeline-timing "$mode" \
        --width 2560 --height 1440 --render-percent 125 --widescreen 1 --skip-opening 0 \
        --fps-limit 60 --interpolation-hz 0 --present-mode fifo --frame-latency 0 \
        --frames 7505 --timeout 240 --frame-timing --real-audio \
        --press 1800:start:6 --press 2700:circle:6 --press 3600:start:6 \
        --press 4500:circle:6 --press 5400:circle:6 --press 7300:circle:6
    cp "$AT1_WORK/out/public-probe.zip" "$RESULTS/$task.zip"
  done
done
python tools/compare_frame_timing.py --source-acks --range 7370:7470 \
  --before "$RESULTS/at1-pipeline-$backend-cpu-before.zip" \
  --after "$RESULTS/at1-pipeline-$backend-cpu-after.zip" \
  --pipeline-gpu "$RESULTS/at1-pipeline-$backend-gpu-before.zip" "$RESULTS/at1-pipeline-$backend-gpu-after.zip" \
  --output "$RESULTS/$backend-pipeline.json"
```

Для pixel A/B повторите тот же ввод и профиль с `--present-frame 7407 --present-frame 7410` вместо `--pipeline-timing`, `--frame-timing` и `--real-audio`. Сопоставьте полное декодированное изображение каждого исходника. Храните исходные кадры и журналы приватно.

## Задержка клика в поле Windows

Замер начинается на выходе `SDL_PollEvent` для принятого своим окном нажатия ЛКМ. Диагностика сопоставляет событие с очередью `PointerBridge`, принятой целью, результатом коллизии и исходником, в котором цветовая отрисовка героя использовала новую позицию. Текущий `at1-tail` связывает оригинальный исходник с `Present_Start` по однозначному ETW-событию внутри вызова, подтверждённого `source-clock` и ACK. Конец интервала для показанного исходника вычисляется как `Present_Start + MsUntilDisplayed` в общей шкале QPC. Семантика клавиатуры, контроллера и мыши сохраняется.

Подготовьте копию сохранения с устойчивой камерой и свободной поверхностью в Виоле. Возьмите один видимый PLAYER, один swap chain, одинаковые настройки и отдельный каталог для каждого запуска. По предварительному проходу выберите диапазон длиной до 256 исходников. Оставьте внутри него запас до и после опыта, включая минимум два показанных неподвижных исходника перед кликом. В измерении с физической мышью нажмите ЛКМ один раз в фокусированном окне. Укажите `--origin physical-mouse`. Внешний стенд, который отправляет событие через Windows или через SDL, использует `injected-os` или `injected-sdl` соответственно. Это происхождение фиксирует оператор. Поле `SDL_Event` само его не удостоверяет. `--press`, `--axis`, replay и `PS2_PAD_SCRIPT` оставьте выключенными во время опыта. Их можно использовать до измеряемого окна для выхода на маршрут с полностью отпущенным вводом.

Следующий пример запускается из PowerShell после подготовки `$player`, `$data`, `$out` и пути `$presentMon` к PresentMon 2.6.0. `$out` и `$data` указывают на существующие выделенные каталоги. Подставьте диапазон предварительного прохода. Обычный встроенный лог PLAYER остаётся в каталоге данных. Команды для `cl` выполняются в Developer PowerShell Visual Studio.

```powershell
$loss = Join-Path $out 'etw_session_loss.exe'
cl /nologo /EHsc /O2 tools/etw_session_loss.cpp /Fe:$loss /Fo:"$out\etw_session_loss.obj" advapi32.lib
$env:AT1_INPUT_RESPONSE_TRACE = '1400:1536'
$env:AT1_RENDER_TAIL_TRACE = $env:AT1_INPUT_RESPONSE_TRACE
$env:AT1_SOURCE_ACK_WINDOW = $env:AT1_RENDER_TAIL_TRACE
$game = Start-Process $player -WorkingDirectory (Split-Path $player) -WindowStyle Normal -PassThru `
  -ArgumentList '--user-data',('"' + $data + '"'),'--profile','desktop-qhd','--interpolation-hz','0','--render-percent','100','--frames','1580'
$presentSession = 'AT1Input_' + $game.Id
$present = Start-Process $presentMon -WindowStyle Hidden -PassThru `
  -ArgumentList '--process_id',$game.Id,'--session_name',$presentSession,'--timed','60','--terminate_after_timed',`
    '--terminate_on_proc_exit','--no_console_stats','--v1_metrics','--qpc_time','--output_file',('"' + (Join-Path $out 'display.csv') + '"')
$samples = Start-Process $loss -WindowStyle Hidden -PassThru -ArgumentList $presentSession,'60' `
  -RedirectStandardOutput (Join-Path $out 'etw-session.csv')
```

Выполните опыт с кликом внутри выбранных исходников и дайте PLAYER штатно завершиться после диапазона. Дождитесь завершения обоих сборщиков. Для примера используют внутренний срез `1420 1533`, PID из запуска и адрес единственного swap chain из CSV. Обновите `$nativeLog` на путь лога этого запуска.

```powershell
python tools/measure_field_input_response.py --native-log $nativeLog --presents "$out/display.csv" `
  --expect-pid $game.Id --swapchain $chain --origin physical-mouse --tail-range 1420 1533 `
  --etw-session "$out/etw-session.csv" | Set-Content -Encoding utf8 "$out/response.json"
```

При уже проверенном внешнем сопоставлении используйте `--bindings` с текстовыми `[native-source-capture]` и `[native-source-present]` из [формата анализа показа](../../../tools/compare_source_scanout.py). Файл должен относиться к тому же PID, swap chain и интервалу и покрывать каждое событие в срезе. Оба способа анализа требуют определённых исходов показа, отбрасывают PresentMon drop и проверяют порядок оригинальных исходников.

`displayed_pose_without_visibility_witness` фиксирует время до системно учтённого показа исходника с движущейся позой. Для вывода о первом **видимом перемещении** героя отдельно проверьте пиксели именно этого прогона и передайте `--visibility` с JSON-объектом вида `{"1200005":"moved"}`. Ключ соответствует `Present_Start` QPC в сохранённом CSV. Маркируйте просмотренные более ранние изображения со стоящим или закрытым героем как `stationary_or_hidden`. Независимая запись с неполным покрытием даст диапазон при более раннем неопределённом исходнике. Анимация ожидания, поворот без перемещения и движение интерфейса не считаются перемещением героя по направлению клика. `--present-frame` меняет график подачи в окно, поэтому не включайте его в измеряемом запуске. Отдельная проверка изображения с ним помогает подтвердить маршрут. Приёмка времени до физического свечения панели и задержки устройства перед SDL требует независимого аппаратного измерения.

## Проверки по владельцам

- Окна и независимые часы: [`test_host_presentation.py`](../../../tests/test_host_presentation.py), [`test_simulation_clock.py`](../../../tests/rendering/presentation/test_simulation_clock.py).
- ACK, очередь/fence и точный захват: [`test_gpu_present_ack.py`](../../../tests/rendering/presentation/test_gpu_present_ack.py), [`test_live_submission_depth_wgpu.py`](../../../tests/test_live_submission_depth_wgpu.py), [`test_present_capture.py`](../../../tests/rendering/presentation/test_present_capture.py). [`test_runtime_scene_motion.py`](../../../tests/rendering/presentation/test_runtime_scene_motion.py) проверяет точные fences, три слота, отказ/просрочку acquire, resize/reset и смену lifetime. В `test_gpu_present_ack.py` отдельно проверяются cap предшественника и отрицательный ACK при потере устройства на старейшем fence. CPU fixture не измеряет GPU и не заменяет сборку PLAYER.
- Геометрия/материал и motion: [`test_engine_scene_motion.py`](../../../tests/rendering/presentation/test_engine_scene_motion.py), [`run_qmap_apron_wgpu.py`](../../../tests/run_qmap_apron_wgpu.py) `--world-motion-only` и `--complete-motion-only` с отдельными рабочими каталогами и `AT1_LINUX_VULKAN_ROOT`. Поля/границы смотрите в [контракте боковой геометрии](../widescreen/native-scene-side-clip.md).
- [`run_qhd_motion_windows.ps1`](../../../tests/run_qhd_motion_windows.ps1) с закреплённым LLVM-MinGW и текущей прямой HAL-библиотекой измеряет подготовленные позы отдельно от EE и окна; `-GpuTimestamps` добавляет собственные аппаратные метки. На Linux эквивалентный компонентный режим: `AT1_BENCH_QHD_MOTION=gpu python -m pytest -qs tests/rendering/presentation/test_engine_scene_motion.py::test_qhd_motion_benchmark`.

Изолированный сравнительный запуск и фазовые счётчики: [Windows PLAYER baseline](../../testing/native-player-baseline.md). Не подавляйте исходный authored camera shake (например, `Event/1.evd: 0x7ffff0b6(2,-1)` до диалога) интерполяцией всего изображения.

**Граница приёмки:** битовое совпадение на стенде, 240 в настройках и даже несколько реально показанных поз не доказывают стабильные 240 Гц. Нужны обычные игровые сцены с движением, фактические интервалы у новых изображений и отдельная проверка пользовательской задержки.
