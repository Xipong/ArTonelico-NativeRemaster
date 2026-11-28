# Изолированный повтор GS: команды и пиксельный контроль

Повтор нужен, чтобы отличить ошибку исходной позы от ошибки GS. Он не ускоряет симуляцию, не изменяет сохранения и сам по себе не разрешает дополнительный present. Начало цепочки — [наблюдение HSE](hse-hook-architecture.md); отдельный QA-путь для world sprite описан в [захвате сцены](../scene/native-scene-capture.md).

## Нативный тракт эффекта до GIF

`at1_native_effect_assets` связывает загруженный TIM с исходным ID изображения и хешем содержимого до передачи в GIF. `at1_effect_author` отдаёт целую упорядоченную группу: исходные HSE-позы, живые версии атласов, очистки, версии промежуточных поверхностей, спрайты и параметры волн. `engine/wgpu_effect.cpp` принимает эти данные, готовит нативные проходы с одним потребителем временной поверхности на волну, сохраняет порядок и не читает GS VRAM. Запись идёт в обычные цветовую и глубинную цели, без CPU readback между проходами. Временные пары color/depth переиспользуются после чередующегося прямого draw: активная группа первой резервирует место, незадействованные пары остаются только в остатке 96 МиБ кэша, а уже записанные задания владеют своими view. `test_effect_renderer_wgpu.py` на Vulkan воспроизводит цепочку поверхность → прямой draw → поверхность; повтор не создаёт текстуры и сохраняет правильный порядок. Это проверка аллокаций и изображения, не замер игрового P99. `test_effect_asset_ingress.py` проверяет оба исходных загрузчика, `test_effect_source_trace.py` — AOT-авторов, `test_engine_scene_motion.py` — настоящий WGPU на розничных HSE/TIM; в последнем камера и режимы материалов заданы проверкой, это не сравнение с живой сценой.

В `tests/test_effect_recipe.py` прямой пропуск оригинального вызова сохраняет часть регистров, но теряет реальные побочные эффекты: учёт выделения и освобождения арен, ссылки HSE и render shadows. `stage_for_cutover` подтверждает только постановку подготовленного графического задания, не разрешение пропустить эти операции. Отключение засчитывается после живого доказательства, что все читатели промежуточных поверхностей обслужены, нелокальное состояние не потеряно и старый проход не выполняется.

Штатный `at1-native-pc-v1` включает source-bound переход [общего двухосевого волнового автора](effect-mode-inventory.md#штатный-native-профиль), отдельной композиции mode 5 и [plain/layered семейств](native-plain-layers.md) до последнего texture-label transform. Пропуск kick сохраняет state-слоты GIF, включая TEX0; удаление старого расчёта и транспорта допускается после миграции последних читателей. `--qualify-authored-effects` добавляет экспериментальные участки (в частности, источник боевых частиц) в отдельном непоставочном профиле. Это не переключатель игрока.

Штатный тракт вертикальной волны и его границы описаны отдельно: [mode 5 — источник, отказ и проверка](native-mode5.md).

Граница cutover переживает выход из цепочки вызовов. После yield разрешение возобновить подавление записей привязано к тому же гостевому потоку, PC/SP/RA, стеку владельца и эпохе цели. `test_mode17_continuation_retail` принудительно берёт существующую ветку yield `0x17C128` и возвращается через `0x17B0C0 → 0x17E7AC → 0x17F24C` в реальных сгенерированных функциях: ни одна из 454 исходных фигур не попадает в GS draw, три выделения/освобождения и память вне области пакетов совпадают с непрерывной ногой. Это проверка с управляемыми входами, не подтверждение хвоста в игровом прогоне. Для живого повтора `AT1_RENDER_TAIL_TRACE` выводит `authored-writer-complete` с числом реальных подмен writer и возобновлений по исходной группе.

### Другие авторы и открытые границы

- World quad: `0x1C2408 → 0x156B64`. Сначала подтвердить actual
  source descriptor, позу, clipping и read/write generations.
- Battle-particle author `0x12F948 → 0x1622BC` и hook `0x1626E8`
  остаются отдельными от HSE wave binding. Qualification-only
  synchronous receipt не доказывает production coverage.
  [Material owner diagnostics](../scene/late-material-origin-census.md).
- `at1_hse_pose_binding.hpp` получает 2D poses из зарегистрированных
  HSE и исходной части. Точный owner/lifetime и ordered capture
  требуются до передачи motion candidate, не просто одинаковый address.
  [Ordered pose handoff](ordered-pose-handoff.md).

## Standalone differential replay

**Одинаковые команды.** [`isolated_replay.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/isolated_replay.hpp) воспроизводит compute submissions на шести отдельных ресурсах: VRAM, swizzle tables, CLUT, scratch, upload cache, decoded texture cache. Перед каждым повтором восстановить начальный снимок, параметры/arena и версии upload cache *для конкретной submission* в исходном порядке. Не исполнять GIF в живом GS и не использовать save/load как изоляцию. [`bounded_readback.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/bounded_readback.hpp) делит чтение на выровненные по 4 байтам куски по размеру staging; пустой/невыровненный диапазон или нехватка байтов — отказ, не успешное сравнение.

`python tests/run_isolated_replay_linux.py --work-dir <private-output> --backend opengl` проверяет повторный запуск, все bindings, разные cache versions и отравленные исходные данные. Проверяйте все шесть private результатов и неизменность live ресурсов. Standalone replay не регистрируется в runtime/launcher и не выдаёт motion ACK.

**Два источника поз — не взаимозаменяемы.**

- World sprite: `sprite_motion_candidate.hpp` связывает соседние source frame/transaction и однозначный completed receipt по actor/component/offset, registry epoch/revision и provenance serial. Одинаковые XY origin, локальная геометрия, transform, material, матрицы `+80/+144`, basis `+336..383` и projected Z/W обязательны; изменяется только экранный XY. `sprite_translation.hpp` отклоняет неподдержанный tile range атомарно. Запись в любой из 30 registry slots, даже тем же указателем, меняет revision, но не удостоверяет срок жизни произвольного allocation. Production motion tests use `tests/test_engine_scene_motion.py`.
- B01 cel 0: `native/at1_owned_hse_stream.hpp` ограничивает исходный GIF 1 MiB; допускает только 13 проверенных спрайтов и одинаковые transfer/palette/state вне них. Ошибка/смена identity отзывает историю, оставляет прежний output; новая совместимая пара может начать историю заново. Для 13 уже принятых scale-1 записей `at1_owned_gpu_sprite_translation.hpp` сохраняет поля вне координат, работает на сетке 1/16 px, общий сдвиг X не более 4 px, границы 640×448 без клипа. Ресурсы, время, камера и owner должны быть подтверждены вызывающей стороной. Через `tiles::build_now` перестроить bins, offsets и dispatch; не переносить старую сетку и не накладывать спрайт поверх оставленного оригинала. `tests/test_hse_gpu_midpoint.py` сверяет результат с независимо нарисованным X=321, `test_hse_gpu_occlusion.py` — непрозрачные передний/задний планы в известном порядке; это тестовая геометрия, не игровой фон.

**Как воспроизвести исходный B01.** Взять `AT1_ELF`, `AT1_SYSTEM_MENU_GENERATED`, `AT1_ANIMATION_PAK`: `tests/test_native_hse_state.py` извлекает `fpack/B01.fp` (SHA-256 `8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2`), `B01_01INI.hse` и пять TIM. Fixture задаёт image bases с шагом 256 GS blocks, palette `2048 + 32*i`, FRAME/scissor/XYOFFSET/TEST, TEXA (TA0/TA1=128, AEM=1) и ALPHA. Исходные actor init/draw и CLUT/TEXFLUSH сохраняют порядок; draw не меняет cel/timer. `tests/test_hse_state_replay.py` дополнительно требует `AT1_WGPU_INCLUDE`, `AT1_WGPU_LIBRARY`; необязательный `AT1_TIM1_GPU_TEST_BACKEND=opengl` только для fixture. Сравнить каждый RGBA-байт CPU/compute при X=320/321/322; ошибка adapter/pipeline не заменяется CPU-pass.

`tests/test_native_hse_sequence.py` + `tests/test_hse_sequence_replay.py` проверяют все 9 cels, 76 исходных тиков и ещё 32 тика terminal clamp. Поворот использует исходные trig-функции, не rigid midpoint. Для локального просмотра: `python tools/hse_sequence_viewer.py <private-readbacks> <new-private.html>` (`sequence.json`, `gpu-0.rgba`…`gpu-8.rgba`); для сравнения трёх поз `python tools/hse_replay_preview.py <private-readbacks> <new-private.html>`. Продолжительность задаётся source ticks, не количеством RAF; preview-loop не свидетельствует об исходном idle loop. На экране RGB непрозрачен, сравнение учитывает alpha. HTML содержит игровые изображения: не публиковать. Описания исходных стендов: [native-hse-state-replay.md в `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-hse-state-replay.md), [native-isolated-replay.md в `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-isolated-replay.md).

Replay проверяет заданную source-команду и GIF/GS state, а не живой
темп игры, физический вывод или полноту сцены. Для активного
presentation owner см. [presentation-timing.md](../presentation/presentation-timing.md).


`tests/test_hse_pose_ingress.py` проверяет фактический retail producer,
а не сцены на presentation output. Старые HSE parity fixtures
`tests/test_battle_hse_midpoint.py`, `tests/test_battle_hse_raster.py`
сохраняют уникальные исходные сравнения. Для retained private rows
нужен `HSE_WITNESS_ZIP` с authenticated `scene.json` и DMA source;
`tests/test_hse_midpoint_native_present.py` также хранит проверку
отказа неполной сцены. Эти три старых fixtures блокированы удалённым
packed replay runtime/header, не являются рабочими baseline routes;
сохранены для переноса уникальных oracle/checks. Runtime
midpoint/replay launcher больше не является способом их запуска.
