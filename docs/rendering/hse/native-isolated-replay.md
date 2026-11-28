# HSE: сравнение исходных данных и нативного рендера

Проверяйте исходную позу, передачу команд и результат рендера отдельно. Начало цепочки — [наблюдение HSE](hse-hook-architecture.md); отдельный QA-путь для world sprite описан в [захвате сцены](../scene/native-scene-capture.md).

## Нативный тракт эффекта до GIF

`at1_native_effect_assets` связывает загруженный TIM с исходным ID изображения и хешем содержимого до передачи в GIF. `at1_effect_author` отдаёт целую упорядоченную группу: исходные HSE-позы, живые версии атласов, очистки, версии промежуточных поверхностей, спрайты и параметры волн. `engine/wgpu_effect.cpp` принимает эти данные, готовит нативные проходы с одним потребителем временной поверхности на волну, сохраняет порядок и не читает GS VRAM. Запись идёт в обычные цветовую и глубинную цели, без CPU readback между проходами. Временные пары color/depth переиспользуются после чередующегося прямого draw: активная группа первой резервирует место, незадействованные пары остаются только в остатке 96 МиБ кэша, а уже записанные задания владеют своими view. `test_effect_renderer_wgpu.py` на Vulkan воспроизводит цепочку поверхность → прямой draw → поверхность; повтор не создаёт текстуры и сохраняет правильный порядок. Это проверка аллокаций и изображения, не замер игрового P99. `test_effect_asset_ingress.py` проверяет оба исходных загрузчика, `test_effect_source_trace.py` — AOT-авторов, `tests/rendering/presentation/test_engine_scene_motion.py` — настоящий WGPU на розничных HSE/TIM; в последнем камера и режимы материалов заданы проверкой, это не сравнение с живой сценой.

В `tests/rendering/effects/test_effect_recipe.py` прямой пропуск оригинального вызова сохраняет часть регистров, но теряет реальные побочные эффекты: учёт выделения и освобождения арен, ссылки HSE и render shadows. `stage_for_cutover` подтверждает только постановку подготовленного графического задания, не разрешение пропустить эти операции. Отключение засчитывается после живого доказательства, что все читатели промежуточных поверхностей обслужены, нелокальное состояние не потеряно и старый проход не выполняется.

Штатный `at1-native-pc-v1` включает source-bound переход [общего двухосевого волнового автора](effect-mode-inventory.md#штатный-native-профиль), отдельной композиции mode 5 и [plain/layered семейств](native-plain-layers.md) до последнего texture-label transform. Пропуск kick сохраняет state-слоты GIF, включая TEX0; удаление старого расчёта и транспорта допускается после миграции последних читателей. `--qualify-authored-effects` добавляет экспериментальные участки в отдельном непоставочном профиле и не является переключателем игрока. Штатный hook боевых частиц действует без этого флага.

Штатный тракт вертикальной волны и его границы описаны отдельно: [mode 5 — источник, отказ и проверка](native-mode5.md).

Граница cutover переживает выход из цепочки вызовов. После yield разрешение возобновить подавление записей привязано к тому же гостевому потоку, PC/SP/RA, стеку владельца и эпохе цели. `test_mode17_continuation_retail` принудительно берёт существующую ветку yield `0x17C128` и возвращается через `0x17B0C0 → 0x17E7AC → 0x17F24C` в реальных сгенерированных функциях: ни одна из 454 исходных фигур не попадает в GS draw, три выделения/освобождения и память вне области пакетов совпадают с непрерывной ногой. Это проверка с управляемыми входами, не подтверждение хвоста в игровом прогоне. Для живого повтора `AT1_RENDER_TAIL_TRACE` выводит `authored-writer-complete` с числом реальных подмен writer и возобновлений по исходной группе.

### Другие авторы и открытые границы

- World quad: `0x1C2408 → 0x156B64`. Сначала подтвердить actual
  source descriptor, позу, clipping и read/write generations.
- Боевые частицы идут через отдельный [source-bound контракт](effect-mode-inventory.md#боевые-частицы-вне-режимов-hse), не через HSE wave binding.
- `at1_hse_pose_binding.hpp` получает 2D poses из зарегистрированных
  HSE и исходной части. Точный owner/lifetime и ordered capture
  требуются до передачи motion candidate, не просто одинаковый address.
  [Ordered pose handoff](ordered-pose-handoff.md).

## Как проверить

Команды запускаются из корня репозитория в изолированном каталоге [по инструкции тестирования](../../testing/portable-validation.md). Для CPU-эталонов нужны C++20 и pytest, но не игровой архив:

```sh
python -m pytest -q tests/rendering/geometry/test_sprite_translation.py \
  tests/rendering/geometry/test_owned_gpu_sprite_translation.py \
  tests/rendering/effects/test_owned_hse_stream.py \
  tests/rendering/effects/test_owned_hse_ordered_replay.py
```

Эталоны проверяют привязку world sprite к завершённой source submission, отказ при выходе за допустимые границы и неизменность входа при отказе, а для B01 — сохранение соседних GIF-пакетов, порядка и полей вне координат. Эти проверки не строят GPU-кадр и не заменяют исходное вычисление позы.

Нативные пиксели и порядок проверяются через закреплённый Linux `wgpu-native` и Vulkan; `AT1_LINUX_WGPU_ROOT` должен указывать на SDK с `include/webgpu` и `lib/libwgpu_native.so`:

```sh
python -m pytest -q \
  tests/rendering/presentation/test_engine_scene_motion.py::test_engine_scene_motion_wgpu \
  tests/rendering/effects/test_effect_renderer_wgpu.py::test_effect_renderer_warmup
```

Для сравнения с источником на розничных данных нужны точные JP `AT1_ELF` и `AT1_SYSTEM_MENU_GENERATED`:

```sh
python -m pytest -q \
  tests/rendering/effects/test_effect_recipe.py::test_mode17_continuation_retail \
  tests/rendering/effects/test_effect_wave_family_wgpu.py::test_wave_family_retail_vulkan
```

Для отдельной проверки исходного B01 добавьте `AT1_ANIMATION_PAK` и запустите `python -m pytest -q tests/rendering/effects/test_native_hse_state.py tests/rendering/effects/test_native_hse_sequence.py`. Они проверяют исходный HSE/GIF, последовательность из девяти cels и terminal clamp; поворот задают оригинальные trig-функции. Другая проверка, `python -m pytest -q tests/rendering/presentation/test_engine_scene_motion.py::test_engine_scene_retail_hse_wgpu`, требует Vulkan SDK, установленные компоненты в `AT1_EFFECT_DATA` и точные приватные записи в `AT1_RETAINED_RUNS`. Она сравнивает offscreen-кадры с независимой отрисовкой авторской позы, в том числе перекрытие и восстановление фона; камера и материалы заданы стендом, а не сняты из живой сцены.

**Границы.** Сравнения не доказывают темп игры, motion ACK, scanout или полноту живой сцены; см. [контракт показа](../presentation/presentation-timing.md). Шестибуферный повтор и побайтовая CPU/compute-проверка packed GS относились к удалённому raster backend. Не используйте исторический `test_hse_sequence_replay.py` как маршрут приёмки: он всё ещё требует удалённые `gs.wgsl` и tile backend. Native WGPU не заявляет побайтовый паритет с этим backend. Приватные readbacks и HTML из них не публикуются.
