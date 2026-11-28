# Тайминг: симуляция, источник, движение и показ

`fps_limit` ограничивает **показы**, `interpolation_hz` выбирает сетку промежуточных поз. Ни одна настройка не задаёт частоту EE/VU или игровых событий. [Настройки видео](video.md) · [Точный захват](native-present-capture.md) · [Карта проекта](../../PROJECT_MAP.md).

## Владельцы

| Граница | Канонический код | Что подтверждает переход |
| --- | --- | --- |
| Игровой тик → исходный кадр | [`host/window.cpp`](../../../upstream/runtime/host/window.cpp): `pace`, `service_gpu_presentation`; [`simulation_clock.hpp`](../../../upstream/runtime/host/simulation_clock.hpp), [`presentation.hpp`](../../../upstream/runtime/host/presentation.hpp): `SourceEdge`, `Boundary` | Токен исходной картинки и отдельное разрешение её показа. Ранний seal не ускоряет симуляцию и не подтверждает ввод. |
| Команды → GPU | [`gpu.cpp`](../../../upstream/runtime/runtime/src/gs/gpu/gpu.cpp): `post`, `LiveSubmissions`, `seal_pc_scene` | CPU handoff освобождает владельца, не GPU-кредит. Префикс освобождается по успешному точному индексу своей эпохи; неполный, чужой или неуспешный callback не продвигает его. Штатно до двух отправок, при точном захвате — одна. Буферы и attachments удерживаются до последнего читателя. |
| Исходный кадр → SDL/WGPU | `gpu.cpp`: `present`, `present_scheduled_picture`, `present_retained` | `Boundary` проверяется до acquire. Первый успешный Present подтверждает ровно тот исходный токен; вытеснение, отказ или обработанная потеря устройства возвращают отрицательный ACK. Старый кадр после ACK не повторяет попытку в очереди исходников и не занимает слот, нужный следующему. |
| Известная пара → новая поза | [`hwdraw.cpp`](../../../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp): `seal_motion`, `OrderedSceneFrame`; [`scene_motion_output.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/scene_motion_output.hpp); [`motion_presenter.cpp`](../../../upstream/runtime/engine/motion_presenter.cpp); `gpu.cpp::present_motion` | Закреплённые color/depth, подтверждённое соответствие и два точных исходных токена. Отдельный output bank, индекс записи и индекс последнего чтения. Если точный draw — единственная незавершённая отправка, blit может последовать за ним в той же очереди без ожидания CPU callback. Это не помечает draw завершённым и не разрешает соседнюю работу занять кредит. Успешная необязательная поза не создаёт source или pointer ACK. |

Повтор — blit ранее удержанного изображения, не новый игровой кадр. Он не записывает задержанные GS uploads и не продвигает историю полей. Предыдущее interlaced поле должно быть соседним и принадлежащим фактически показанному режиму: сравнения одного размера недостаточно. Явный redraw, точный захват и обычный idle-повтор имеют разные правила допуска.

<a id="ordered-model-motion-admission"></a>
## Допуск упорядоченной нативной сцены

`seal_motion` сохраняет порядок исходных действий и точные lease цвета, глубины и текстур. Если следующий банк пишет общий Z до seal, старый рецепт может использовать только замороженную глубину своей ревизии. Камера, layout, generation, материал, topology, разрывы и исходные идентификаторы проверяются на границе их владельца. Частично удержанный слой сам по себе не удостоверяет полный кадр.

`OrderedSceneFrame` хранит упорядоченные ссылки на постоянные world resources и подготовленные recordings эффектов. Исходный кадр и все выборки используют одинаковые локальные vertex/index buffers и image leases. Пара связывает состояние одинаковых экземпляров; выборка обновляет камеру, model/billboard/bone transforms, свет, материал и параметры эффектов. Подготовки пары экранных vertex streams больше нет. Неизменившийся ресурс не загружается заново, а повтор той же выборки не отправляет uniforms. UI, transfers и операции поверхностей сохраняются на своих местах. Игровой picking по-прежнему использует собственную исходную матрицу и ACK показанного источника.

[`gs.cpp`](../../../upstream/runtime/runtime/src/gs/gs.cpp) фиксирует время EE при публикации исходного маркера. `MotionSource` хранит его вместе с эпохой исходника, отдельно от дедлайна и времени отправки GPU. [`scene_motion.cpp`](../../../upstream/runtime/engine/scene_motion.cpp) переводит выбранный существующим планировщиком момент окна в авторский интервал A/B. Фаза не зависит от номера draw, ACK или скорости GPU.

На номинальной сетке 60→240 возможно до трёх промежуточных поз. 120/144/165/200 используют ту же выборку времени; cap и сроки исходников могут исключить часть слотов, в том числе на некратной сетке. Режим ограниченной пары предлагает не более одной позы в свободном интервале. Если исходный дедлайн наступил, новый источник важнее; не продлевайте его ради GPU-записи или показа промежуточного. При разрыве, reset/load, resize, меню, просрочке или отказе acquire/ресурса сохраняется корректный исходный путь. Пропущенные интервалы не догоняются.

`motion::publish` подготавливает только банки достижимых порядковых слотов; запасная одиночная поза требует один банк. Неподготовленный или занятый последним GPU-читателем банк не отнимает lease исходника и не отзывает соседние слоты. Решение о запасном окне опирается на доступные выходные такты и неизменный дедлайн B, а не на то, меньше ли измеренный интервал производства номинального тика. [Привязка камеры к клику](../../input/core/native-pointer-ui.md#dialogue-choices-and-walking) остаётся отдельной от ACK и от счётчика показов.

На DX12 для номинального слота с двумя уже отправленными исходниками оконный поток может заранее записать команды на один такт вперёд и передать их существующему Finish worker. Это подготовка без acquire, GPU submit или ожидания исходных fences. Готовый worker будит окно. Проверки очереди, времени показа и первого права исходника остаются на обычной границе допуска; истёкшая запись отбрасывается.

<a id="avoid-duplicate-scanout-on-a-sealed-native-scene"></a>
## Повтор и смена владельца

`window.cpp` будит оконный владелец по точному render-ready/source edge. FPS cap, idle grace и граница игры не взаимозаменяемы. Закрытый cap проверяется до acquire: оставленный без Present образ DX12 может задержать последующий acquire. После успешной подачи освобождаются view и swapchain image, затем обрабатываются необязательные callback завершения. Потеря устройства, которую WGPU сообщает через callback, завершает активный исходный токен отрицательным ACK даже при ожидании старейшего fence до acquire. Ошибка внутри C API, не вернувшая управление, не может создать квитанцию со стороны C++.

<a id="mixed-native-scene-submission-and-terminal-surface-errors"></a>
## Как снимать время

1. Зафиксируйте baseline/candidate SHA, фактический backend и present mode, профиль сборки, источник данных, ввод, cap, масштаб и разрешение. Не сравнивайте Vulkan с DX12 как эффект кода. Для QHD/100% и QHD/125% повторяйте один маршрут; 1280×800/100% на десктопе — ориентир, не проверка Steam Deck. Точные pixel captures и прогон скорости — разные запуски.
2. [`tools/probe_portable.py`](../../../tools/probe_portable.py) `--frame-timing` измеряет интервалы EE в обычном режиме. [`compare_frame_timing.py`](../../../tools/compare_frame_timing.py) с `--range FIRST:LAST --source-acks --motion-presents` отдельно считает оригиналы и успешные новые позы, интервалы и 1%/0,1% low по новым показам. Запишите `AT1_SOURCE_ACK_ROUTE=1` и охватите `AT1_MOTION_PRESENT_TRACE=FIRST:LAST` весь интервал с движением в обоих прогонах: сравнение не рассчитает частоту по неполному журналу. Повторы, готовые слоты и GPU submissions не считаются новыми позами. Отдельная проверка `--route-range` с `--source-acks --strict-18ms` отказывает при пропуске, дубликате или интервале ≥18 мс между исходниками в заявленном диапазоне.
3. `[window-stats]` даёт tail **успешных вызовов приложения** по `recent_intervals`, не GPU completion или scanout. Для проверки узкого места `AT1_RENDER_TAIL_TRACE=FIRST:LAST` связывает EE→VU, очередь, запись, submit, fence, acquire и Present на одной монотонной шкале. `AT1_GPU_LIVE_TRACE_MS` дополнительно отделяет `Finish` от `Submit` и surface. Вложенное время не складывайте. `--hitch-ms` влияет на режим регистрации/подачи: используйте для диагностики, а не обычного A/B.
4. Для физического вывода атрибутируйте точный PID и swapchain. [`compare_source_scanout.py`](../../../tools/compare_source_scanout.py) сопоставляет точные QPC-квитанции, а не соседние строки. Без Display событий на неактивном рабочем столе нет измерения физического вывода. При отдельной проверке VRR сопоставьте scanline и ETW IRQ одного выхода; PresentMon сам по себе этого не устанавливает.

<a id="native-density-125-timing"></a>
### Тяжёлый маршрут с волнами, QHD/125%

Из корня проекта в общем workspace, с `PLAYER` и `GAME_DATA` как абсолютными путями, в новом изолированном запуске:

```bash
../../scripts/agent-storage run --task at1-wave-timing --keep out/public-probe.zip -- bash -c '
  args=(); while IFS= read -r tap; do args+=(--press "$tap"); done < tests/fixtures/opening-wave-inputs.txt
  exec ../../scripts/agent-python -B tools/probe_portable.py --route --root "$1" --game-data "$2" \
    --resource-pack localization/ru-opening/nemo.at1pack --gpu-backend dx12 \
    --width 2560 --height 1440 --render-percent 125 --widescreen 1 \
    --fps-limit 240 --present-mode fifo --frame-latency 0 --frames 31000 --timeout 1040 \
    --frame-timing --real-audio "${args[@]}"
' _ "$PLAYER" "$GAME_DATA"
```

Окно волн — EE `27300:27400`, не всё время кампании. Отдельно сравните исходники, интервалы P50/P95/P99/max и аудио. Для воспроизведения изображения замените `--frame-timing --real-audio` на выбранные `--present-frame`; для реально показанной позы используйте отдельный `--qa-motion-witness FIRST,LAST` и храните его изображения приватно. Агрегат `[motion-output] interior` считает успешные Present, `paired` и `draw_submitted` не являются показом.

<a id="same-windows-executable-fxc-versus-app-local-dxc"></a>
### Backend и компилятор

Берите фактический backend и DXC/FXC из PLAYER log; установленный DLL или объявленная опция не устанавливают, что выбран именно этот маршрут. Сравнение swapchain buffering не измеряет лимит `LiveSubmissions`. Для A/B на одном PLAYER установите `AT1_GPU_SUBMISSION_DEPTH_QA=2`, `3` или `4` в дочернем процессе; проверьте значение в `[gpu] live submission limit`. Штатное значение остаётся 2, точный захват — 1. [`test_live_submission_depth_wgpu.py`](../../../tests/test_live_submission_depth_wgpu.py) проверяет одну сборку с разными кредитами; [`test_native_source_memory_runtime.py`](../../../tests/test_native_source_memory_runtime.py) проверяет упорядоченное наследование CLUT при обороте слотов. Offscreen не измеряет задержку ввода или выигрыш в кампании.

## Проверки по владельцам

- Окна и независимые часы: [`test_host_presentation.py`](../../../tests/test_host_presentation.py), [`test_simulation_clock.py`](../../../tests/test_simulation_clock.py).
- ACK, очередь/fence и точный захват: [`test_gpu_present_ack.py`](../../../tests/test_gpu_present_ack.py), [`test_gpu_upload_batch.py`](../../../tests/test_gpu_upload_batch.py), [`test_present_capture.py`](../../../tests/test_present_capture.py). [`run_gpu_presentation.py`](../../../tests/run_gpu_presentation.py) `--linux-only` запускает контролируемый CPU стенд production-границ, не GPU-бенчмарк.
- Геометрия/материал и motion: [`test_engine_scene_motion.py`](../../../tests/test_engine_scene_motion.py), [`run_qmap_apron_wgpu.py`](../../../tests/run_qmap_apron_wgpu.py) в `agent-storage` с `AT1_LINUX_WGPU_ROOT`. Поля/границы смотрите в [контракте боковой геометрии](../widescreen/native-scene-side-clip.md).
- [`run_qhd_motion_windows.ps1`](../../../tests/run_qhd_motion_windows.ps1) с закреплёнными LLVM-MinGW и wgpu-native измеряет подготовленные позы отдельно от EE и окна; `-GpuTimestamps` добавляет собственные аппаратные метки. На Linux эквивалентный компонентный режим: `AT1_BENCH_QHD_MOTION=gpu python -m pytest -qs tests/test_engine_scene_motion.py::test_qhd_motion_benchmark`.

**Граница приёмки:** битовое совпадение на стенде, 240 в настройках и даже несколько реально показанных поз не доказывают стабильные 240 Гц. Нужны обычные игровые сцены с движением, фактические интервалы у новых изображений и отдельная проверка пользовательской задержки.
