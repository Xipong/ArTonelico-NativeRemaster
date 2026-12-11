# Проверка аудита потребителей работы

Дата: 11 декабря 2026 года. База всех сравнений с main:
`c7ca8fc7c90d6bec7495fdcfa16a2ee282d072cc`.
Причины изменений, владельцы и исследованные подсистемы описаны в
[аудите](../runtime/engine-demand-audit.md).

Числа ниже относятся к исполненным сценариям. Draw, копирование, GPU
submission, исходный тик и Present учитываются отдельно. Эти результаты
не являются измерением ускорения всей игры на пользовательской видеокарте.

### SHA проверенной сборки и публикация в GitHub

Ниже используются исходные локальные commit SHA, к которым привязаны
build receipts и измерения. GitHub connector при публикации сохраняет
деревья файлов и границы небольших коммитов, но создаёт собственные
author/date metadata. Поэтому опубликованные commit SHA отличаются.
Для всех 39 исходных ревизий до `a203c618a` отдельно проверены точное
равенство Git tree, порядок родителей и исходное сообщение с trailer
`Source-commit`. [Таблица соответствий](engine-demand-audit-commits.json)
содержит все использованные измеренные ревизии; последующие изменения
документации не входят в этот снимок.

Например, проверенный renderer `e518a032e` опубликован как
`505b676464e24310fc38316979ecafa4226f3dd4`, а окончательная production-ревизия
`6e9d7ca7e` как `4fa219de1acbff9e35c4e1d93123b1c75b554246`.
Это одинаковые деревья исходников, а не новые варианты бинарников.

## Среда и происхождение сборок

- Linux, Clang 19.1.7, Rust 1.93, Mesa 25.0.7, llvmpipe LLVM 19;
  `LP_NUM_THREADS=4` для последовательных GPU-проверок.
- SDK собран из исходников выбранного main. Проверены все 156 входов
  canonical receipt. SDK от #372 не использовался: его Vulkan-входы отличаются.
- SHA-256 `libat1_vulkan.a`:
  `8cad7958e63ae312d2e9e038db4cadce145a478709367635ec75740e4cfa14aa`.
- SHA-256 `libat1_vulkan.so`:
  `f21c724f5afb78fbc7790e69badfdb71fd8ef5ee853e10014a86cac4b54da0eb`.
- Renderer executable содержит настоящий renderer и Vulkan backend.
  Обёртки фиксируют реальные вызовы draw/copy/render pass и позволяют
  отклонить конкретное создание attachment/pass для проверки отказа.
  Они не подменяют пиксели эталонными результатами.
- Запись, отправка и последующее чтение RGBA8, R32Uint и D32 проходят через
  GPU. Проверка untouched-плоскостей использует заранее заданные sentinels.
- Сборки, игровые данные и журналы хранятся вне Git. У frozen-результатов
  сохранены manifest с compiler/dependency hashes и SHA-256 executable.

## 1. Реальная работа общей глубины: main и изменение

Одинаковая измеряемая часть fixture перенесена на чистый c7 без изменений production-кода.
До и после используются одни рецепты, размеры, чтения и контрольные пиксели.
На исходном main скомпилированный fixture имеет SHA-256
`57c7f67cd5988c25e474073045b9b2a8aff4e519c6bdfc7be81e8a2985cd9fe4`.

Первый полный набор изменений проверен на `143da113d96a2d4d07a2b31ad927f20961bce379`;
SHA-256 renderer:
`7f8be7456331d6a73681d07a02da2faffd5dcd716c60593d985d795795397ac4`.
Ниже это измерение обозначено как «после». Последующие проверки отдельно
указаны с их ревизиями, чтобы не приписывать раннему executable поздний код.

| Сценарий | main: draw / pass | После: draw / pass | Что доказывает |
|---|---:|---:|---|
| Восемь независимых цветов разделяют Z; читается последний Z | 8 / 8 | 1 / 1 | Семь старых цветов перестали быть обязательными предшественниками |
| Затем действительно читаются семь старых цветов | 0 / 0 | 7 / 7 | Их рецепты сохранены; при чтении всех результатов суммарно всё ещё восемь draw |
| Полная очистка только Z | 2 / 3 | 0 / 1 | Старые цвет и Z не материализуются перед заменой глубины |
| Полная очистка цвета и Z | 2 / 3 | 0 / 1 | Полная замена не читает уничтожаемые пиксели |
| Masked-ветка полной очистки (`motion_clear` / `overwrite_canvas_bank`) | 1 / 2 | 0 / 1 | Реальная очистка остаётся, предшествующий растр исчезает |
| Частичная запись, которой нужен seed | 3 / 3 | 3 / 3 | Необходимый производитель и порядок сохранены |

В последней строке в обеих версиях остаются три копирования, 24 576 байт.
Нулевой draw у очистки не означает отсутствие GPU-работы: render pass с
clear по-прежнему записывается. Masked-сценарий исполняет настоящий source
LOp этой ветки, но не рисует предварительно надпись через Canvas API.

На общем успешном пути точные три плоскости совпали с независимыми
ожиданиями. Проверены поздние цвета после нового Z, отменённый первый
encoder частной инициализации и повторная попытка после отказа Canvas.

### Отрицательный контроль ошибки полной замены

Одинаковая обёртка отказа отклоняет именно pass заменяющей операции,
а не предварительную ненужную работу main. Она распознаёт attachment
обоих вариантов: RGBA+R32 в старом пути и R32 в depth-only пути.

Чистый main воспроизводит нарушение: отказавшая полная очистка отзывает
ещё не потреблённого производителя Z другого банка. Его ненужная запись
осталась в отменённом encoder. Поэтому полный baseline fixture имеет
статус **FAIL** на этом новом oracle; успешные строки выше не превращают
весь прогон main в PASS.

Исправленная версия проходит этот oracle: зависимость удаляется после
успешной записи замены. Повторно проверено на `a6d782307` вместе с
исправлением владения encoder.

## 2. Сохранившаяся зависимость готового цвета от чужого Z

Дополнительный witness создан после первого набора исправлений, на
`e115108c96afa65c3428625d5fedaffa8d065efd`.

1. Visual output записывает точное изображение исходной сцены.
2. Независимый output меняет global replay depth revision.
3. Новый исходный банк получает рецепт первой сцены.
4. Потребитель запрашивает только цвет; логический Z никто не читает.

До разделения владельца Z этот запрос выполнял один render pass и один
draw, без копирований, и изменял физическую глубину. При этом отдельная
проверка подтверждала эквивалентность уже готового RGBA. Это доказывает
конкретную ложную зависимость, которую не устранило сокращение списка
`pending_banks` до одного указателя.

SHA-256 отрицательного executable:
`9e0c51efc6ed6274ecc3de492526a34675299515f0b6645cd7ab46b9c323a6e5`.
Исходный log и executable сохранены в `latest-color-before`.

После разделения владельца, на `8a732852fb99ecddefd80437d665e6591381cea2`:

| Наблюдение | До разделения | После |
|---|---:|---:|
| Draw / render pass цветового запроса | 1 / 1 | 0 / 0 |
| Копирование RGBA | 0 | 1, 8192 байта |
| Незапрошенная физическая глубина | Изменена | Сохранена побитово |

Последующее настоящее чтение Z после COW, новой цветовой очистки и
retirement первоначального Gen выполняет один draw. Оба наблюдаемых цвета
сохраняются. Полная замена Z с частичным цветовым draw выполняет только
новый draw и необходимую RGBA-копию, без прежнего производителя глубины.
Проверены отказ Canvas на первом использовании нового private RGBA и
повторная попытка без повторной публикации рецепта; отказ полной очистки
сохраняет производителя как того же, так и другого цветового банка.

Все четыре выбранных сценария этого frozen executable прошли:
`native-latest-color-demand`, `native-source-depth-demand`,
`visual-scene-reuse`, `source-resize-demand`. SHA-256:
`f3526d7b22519d171010348bafb0b4a758eb037683ba4531635e2aa3da3897b4`.
Manifest, executable и log сохранены в `independent-owner-first`.

### RGB24 и пустой depth recipe

Финальный executable e518 проверяет оба настоящих RGB-пути: uploaded words
и captured raster. Проверяются точные alpha, края chart, отдельная sibling
глубина, повтор, физическая перезапись и отказ pass.

| Операция при pending Z | Render pass / draw |
|---|---:|
| Первый RGB24 import с известным исходным RGBA clear | 1 / 1 |
| Повтор идентичных words, chart и clear | 0 / 0 |
| Тот же импорт после настоящей записи цвета | 1 / 1 |
| Позднее чтение пустого depth recipe | 1 / 0 |
| Позднее чтение непустого sibling depth recipe | 1 / 1 |

Первый импорт не исполняет исходный рецепт. Повтор не записывает новый
RGB-проход. Пустой depth recipe использует только R32/D32 и не увеличивает
число texture allocations; он всё ещё имеет настоящий clear pass.
Отказ RGB pass не публикует ложный backdrop receipt. Отказ depth clear
не снимает рецепт. Оба retry проверены точными пикселями.

## 3. Resize и обязательные потребители

Fixture `source-resize-demand` использует настоящий source executor:

| Операция | Draw после изменения | Значение |
|---|---:|---|
| Resize перед полной заменой цвета/Z | 0 | Удержание lease не заставляет выполнять старый рецепт |
| Настоящий читатель стоит перед resize | 1 | Порядок FIFO и старые пиксели сохранены |
| Перенос сохранившейся глубины | 2 | Нужный producer и реальный resize-pass сохранены |
| Перенос сохранившегося цвета | 2 | Нужный producer и resize-pass переносят цвет независимо от замены Z |

Это значения исправленной версии, а не несуществующий отдельный
before/after-замер resize. Проверяется точное содержимое всех плоскостей.

## 4. Численная выборка и интерполяция

Новые проверки включены в `visual-scene-reuse` и прошли в frozen 143da:

- Неудачное восстановление исходного изображения с последующим replay:
  один настоящий вызов animation provider; точные RGBA8/R32Uint/D32.
- Две неудачные проверки visual reuse и запись: три запроса World, одна
  полная численная оценка, одна сохранённая World observation.
- Новая попытка при той же временной отметке заново читает live channel
  и видит изменённое значение. Время само по себе не становится cache key.
- Восемь World operands для prefix proof и последующая запись: восемь
  provider calls; точные выходные плоскости.
- Сохранены существующие oracle layout changes, camera и выборки на
  временах, соответствующих 60/120/240 FPS.

Это счётчики выполненных новых сценариев, без выдуманного baseline-числа.
Main уже имел общий `SceneSampler` для части channel observations.
Устраняется повторение полной `WorldSample`, animation provider и model
uniform между потребителями одной попытки.

Отдельно прошли:

```text
tests/rendering/presentation/test_visual_scene.py::test_visual_target_leases_vulkan
tests/rendering/effects/test_native_effect_geometry_vulkan.py::test_native_effect_geometry_vulkan
```

Результат: **2 passed**, 178,57 с. Время включает сборку и не является
измерением рендера. Второй тест проверяет 448 точных vertex parity случаев
и реальные RGBA/D32 для motion, camera, fade, clipping, reuse и lifetime.

## 5. Отказ записи и владение encoder

Отрицательный контроль взят с production `e052c7ead` и добавленным oracle.
Три реальные ошибки Canvas проходят через `submit_until`, не доходя до
GPU submission. Выделенных command pools становится 4 вместо исходных 2.
Executable завершается с FAIL на проверке сохранения владения.

На `a6d782307b77c56998524e4f1444d6ef2c78a164` те же три отказа:

| Показатель | До | После |
|---|---:|---:|
| Выделенные command pools перед попытками | 2 | 2 |
| После трёх отказов | 4 | 2 |
| GPU submissions этих попыток | 0 | 0 |

Счётчик SDK включает свободные пулы, поэтому использованы три отказа,
превышающие первоначальный запас. Полный `native-source-sprites` прошёл
также обычную передачу, bounded prefix, удержанный submit worker, uploads
и пиксели. Validation errors: 0. Отдельно прошёл строгий
`native-source-depth-demand` с исправленным fault selector.

Это доказательство lifetime encoder и его ресурсов. Не заявляется общий
транзакционный откат всех metadata source journal при произвольной ошибке.

## 6. Удалённый producer эффектов и canonical AOT

`test_effect_asset_ingress.py::test_retail_tim_loader_ingress`:
**1 passed**, 20,84 с, ASan и UBSan. Использованы реальные named/FP loader
срезы retail ELF и TIM-данные. Сохранены TIM8 admission, image id/generation,
palette changes, foreign-format invalidation, immutable lease после
освобождения RAM и retirement/reset. LeakSanitizer отключён отдельно:
ptrace этой среды мешает его запуску.

Проверка authored AOT stage сначала выявила устаревший test oracle и
воспроизвела его падение на неизменённом c7. `metadata.before` сравнивался
с audio-only промежуточным продуктом, хотя canonical compiler выдаёт все
выбранные stage hooks до transforms. В `e052c7ead` fixture получает
реальный вход authored transform. Проверки композиции audio→full,
сохранения несвязанных writers и отказа при повреждении raw input оставлены.

`tests/rendering/effects/test_instrument_authored_effect.py`:
**1 passed**, 16,75 с. Generated-файлы и receipts вручную не редактировались.

Canonical AOT для проверенной renderer-ревизии `e518a032e` повторно
выдан из того же raw input и проверен: 194 outputs, 674 source bindings. Единственное побайтовое
изменение относительно c7 находится в `unit_0003.cpp`: удалён вызов
`finish_tim2(c)`. Остальные 193 generated outputs идентичны.

## 7. Итоговый набор GPU-fixture

На frozen 143da первоначально прошли десять выбранных сценариев.
После разделения рецептов, RGB24 и исправления snapshot-маркеров весь
набор повторён и дополнен двумя сценариями. Итог: **12/12 PASS**, exit 0,
Vulkan validation errors отсутствуют.

Проверенный HEAD: `e518a032e26d5abefe6f7b17f5ddb47e3410eb65`.
Последнее изменение renderer: `93a810774`.
Binary SHA-256:
`015365f5588a1793b972c90ce34aa7297cb092277699d265f5dd95e034c65917`.
Manifest SHA-256:
`49b855c07a853ebf00bf18cd5e221e0c13741f2c18d6a2077328d355a3b80e77`.
Полный executable, manifest, log и результат сохранены в
`independent-owner-final-e518`.

```text
native-source-depth-demand
native-source-depth-work
native-latest-color-demand
native-source-depth-lifetime
source-resize-demand
visual-scene-reuse
native-source-sprites
native-depth-owner
native-source-seed-receipt
retained-feedback-prefix
world-persistent-source
partial-replay-snapshots
```

Последний работает с 3200×1800 и проверяет неполные копирования с
ненулевыми untouched sentinels между submissions. Seed receipt проверяет
current tuple, независимый visual output и границы encoder/bank/generation.
Retained feedback проверяет перекрытия, scissor, маски и порядок глубины.
Существующий контроль его batching не выдаётся за новую оптимизацию PR.
Lifetime-сценарий проверяет общий reset, освобождение рецепта перед
повторным использованием единственного backing и сохранение настоящего
shared читателя после удаления цвета. В финальном source-sprites также
повторно выполнен encoder-failure oracle: 2 → 2 пула после трёх отказов.

Существующие sprite fixtures, которые читают сразу три плоскости,
обновлены на явный запрос Z перед цветом. Их expected pixels сохранены.
Отдельные проверки отсутствующего Z-потребителя по-прежнему читают
физические sentinels без разрешения логического Z.

Воспроизведение на собранном SDK:

```bash
AT1_LINUX_VULKAN_ROOT=/absolute/path/to/current-sdk \
AGENT_OBJ_DIR=/absolute/path/to/outside-git-build \
AT1_VK_VALIDATION=1 LP_NUM_THREADS=4 \
python3 tests/rendering/presentation/run_native_motion_prefix_vulkan.py \
  native-source-depth-demand native-source-depth-work source-resize-demand \
  native-latest-color-demand native-source-depth-lifetime \
  visual-scene-reuse native-source-sprites native-depth-owner \
  native-source-seed-receipt retained-feedback-prefix world-persistent-source \
  partial-replay-snapshots
```

Четыре строгих новых сценария demand/late-color/lifetime/resize включены в
`MOTION_SURFACE_CASES` существующего CI. Они запускаются и в полном
motion-prefix наборе, и в сокращённом renderer gate.

## 8. Настоящий PLAYER и границы игрового прогона

Canonical baseline PLAYER собран из c7. AOT прошёл проверку всех 194
generated outputs и 674 source bindings. Binary SHA-256:
`5badf37b59031cd58e7f1849559c6b02a8f7e65fc57d067ea34531c601e53519`.

Первый обычный маршрут содержит 2220 EE-тиков, 640×360, source 60 / FIFO120,
одинаковые pad actions, RTC, исходную карту памяти и реальные SDL/Pulse
audio callbacks. Native pixel/plane captures не вооружены: они добавили
бы самостоятельных потребителей физических поверхностей.

Процесс завершился с кодом 0, все 2220 тиков исполнены, 1514 успешных
presents, failed presents 0, финальный GPU fence 1921 завершён. Однако
aggregate validation имеет **FAIL**: WSI получил 1515 drawables, а явных
успешных Present было 1514. Shutdown умеет освобождать приобретённый,
ещё не использованный drawable через `discard_acquisition`; этот путь
не входит в счётчик явных Present. В этом запуске discard отдельно не
измерялся, поэтому причина лишней acquisition здесь не доказана.
Канонический gate не ослаблялся.
Исходный FAIL сохранён; его нельзя называть полным успешным E2E-прогоном.

Игровой маршрут здесь проверяет выполнение реальной цепочки и наблюдаемые
состояния. Число Present или wall time одного запуска не доказывают
ускорение либо визуальную эквивалентность всей игры.

### Обычный PLAYER после изменений renderer

PLAYER собран на `e518a032e` с заново проверенной canonical AOT.
SHA-256 binary:
`a08788b1c02e12238b8357c807b89177dd6edc9a8f31a07c3a6861028ed6a04d`.
Переиспользованные compiler artifacts имеют проверенные dependency closures;
последние три изменённые renderer TU и PCH скомпилированы заново.

| Наблюдение обычного запуска | main c7 | После изменений |
|---|---:|---:|
| Native exit / EE ticks | 0 / 2220 | 0 / 2220 |
| Успешные / failed Present | 1514 / 0 | 1547 / 0 |
| WSI acquisitions | 1515 | 1548 |
| Завершённый GPU fence, все submissions в retirement journal | 1921 | 1961 |
| Scene image reuses | 928 | 917 |
| Контрольные guest states / pad changes | 148 / 30 | 148 / 30 |

Все 148 checkpoint строки и 30 изменений ввода совпали побайтно, итоговая
карта памяти также совпала. Оба aggregate `result.json` имеют **FAIL** на
строгом условии acquired = presented: в обоих есть одна неучтённая в этом
счётчике acquisition. Эти запуски не измеряли освобождение unused drawable,
поэтому конкретный discard в них не объявляется доказанным.

Обычные запуски имеют независимые реальные часы вывода и аудио. Их
output/source-ACK/audio schedules различаются. Количество Present и
submissions выше приведено как наблюдение, без приписывания разницы FPS
или стоимости исправлений.

**Аудиоэквивалентность не установлена.** Native PCM проверен, но PCM/SPU
hashes различаются: 61 699 audio events / 7 237 632 PCM bytes на main и
61 678 / 7 151 616 после изменений. У candidate есть шесть unavailable
чтений music lane, у baseline нет. Они локализованы в начале/повторном
старте cues: native audio heartbeat 386/member 77, 671/member 61 и
1339/member 59, все при offset=0. Это счётчик `at1_mono_audio::game_tick`,
а не номер EE-кадра. Ни одного такого события на положительном offset нет.

Суммарно это 192 mixer frames, 4 мс при 48 кГц, без вклада music lane.
`mix_music` выходит до увеличения `played`, поэтому начальные семплы
не перескакиваются: старт задерживается до готовности. Для member 59 в
обоих журналах есть одинаковый restart 928→0. Это не само по себе device
underrun. Четыре миллисекунды описывают только onset gaps: сдвиг cursor
сохраняется в дальнейшей дорожке до следующей замены или restart.

Независимая сверка всех 55 492 producer PCM-блоков `P` установила одинаковое
положение каждого блока относительно host pacing markers `F`, но разные checksums
у 31 178 блоков. Это три непрерывных диапазона: 13 412–21 268,
21 856–34 473 и 44 790–55 492, начинающиеся после F-маркеров 537, 874 и
1791. Это порядковые номера `g_pipe->frame` markers, записанных при steer,
а не прямые EE frame ids. Каждый старт расхождения находится через 39 P-блоков после
соответствующего unavailable music event. Это согласованность двух
журналов, а не записанный между ними join key.

Причина различия readiness и слышимость не установлены; нельзя приписать
все различия только callback schedule или назвать их шестью изолированными
PCM-блоками. Production audio-код и его QA observer побайтно одинаковы
в двух сборках. Детальные журналы и сравнение сохранены отдельно от
проверки графических изменений.

#### Дополнительные аудиоконтроли

После обнаружения расхождения выполнено ровно по одному повтору каждого
обычного PLAYER. Исполняемые файлы, AOT, inputs, настройки, affinity и
runner не менялись; использованы новые output paths и отдельные Xvfb/Pulse
порты. Во время каждого запуска CPU/GPU не были заняты сборкой. Повторы
не использовались для выбора более удобного результата.

| Обычный запуск | Music unavailable / ready observations | Acquired / presented | Строгий WSI gate |
|---|---:|---:|---|
| Main, первый | 0 / 41 644 | 1515 / 1514 | FAIL |
| Main, повтор | 0 / 41 644 | 1348 / 1347 | FAIL |
| Кандидат, первый | 6 / 41 638 | 1548 / 1547 | FAIL |
| Кандидат, повтор | 1 / 41 643 | 1536 / 1535 | FAIL |

В каждой ленте одинаковы положения всех 55 492 producer P-блоков
относительно F-маркеров. Два запуска main имеют полностью одинаковые
P-checksums и побайтно одинаковый source-audio decision tape. Контроль
main не воспроизвёл ни одного onset gap.

В повторе кандидата единственный unavailable произошёл при первом старте
member 59: block 44 721, native audio heartbeat 1339, offset 0. В первом
кандидате задержка этого member была при последующем restart, block
44 751. Повтор кандидата отличается от main только 30 P-блоками
44 760–44 789; после restart P-checksums опять совпадают с main. Все 148
guest checkpoint строки, 30 изменений ввода и итоговая карта совпали
во всех четырёх запусках.

Таким образом, startup readiness различается даже между двумя запусками
одного candidate executable. Это не доказывает отсутствия влияния ветки:
оба запуска main пока без onset gaps. Аудиоэквивалентность остаётся
неподтверждённой. Четыре исходных WSI FAIL и все аудиорезультаты сохранены.
Callback PCM также различается, но его независимое расписание не
объясняет расхождение producer PCM.

### Пассивный наблюдатель реальных потребителей

Для отдельной диагностической сборки установлены одинаковые probes
запроса, завершения записи и lifetime. Они не включают tail trace,
fixed-output schedule, GPU queries или native capture, не удерживают
resource leases и не меняют решения renderer. Цена CPU/памяти наблюдателя
не объявляется нулевой; этот executable не используется для замера FPS.
Установщик, scalar event lane, parser и необязательный route adapter
сохранены в [tools/retail_workload/source_demand](../../tools/retail_workload/source_demand/README.md).

Baseline diagnostic binary SHA-256:
`72ca189a9fc9493c3993e393dc41d827f0001f9bcac9dfda2a64eb4de19d9954`.
Его immutable build receipt сохраняет реальные compiler commands и
dependency closure как для 248 переиспользованных, так и для 89 заново
скомпилированных artifacts. PCH собран в новой canonical path.

Запуск `retail-baseline-demand` прошёл собственный диагностический gate:
2220 EE-тиков, 1672 успешных Present, 0 failed, 8811 событий наблюдателя,
без dropped/outside/contextless. Все 148 guest checkpoint hashes и все
30 изменений ввода совпали с первым обычным маршрутом. В этом запуске
WSI имеет 1672 acquired = 1672 presented + 0 discarded; единственная
лишняя acquisition предыдущего запуска не воспроизвелась. Его исходный
aggregate FAIL по-прежнему сохранён отдельно.

| Наблюдение в baseline | Количество |
|---|---:|
| Завершённые прямые physical `OwnedScene::record` | 2295 |
| Повторное исполнение retained source recipe | 393 |
| Завершённые visual `OwnedScene::record` | 549 |
| Source materialization по запросу RGB24-импорта | 368 |
| Source materialization на Copy | 23 |
| Source materialization на VisualResolve | 1 |
| Принудительный предшественник другого банка | 1 |
| Успешное восстановление исходного цвета копией готового output | 0 |

Из 393 retained source записей 369 имеют **ноль actions**, 23 имеют
одно action, одна имеет 38. Пустой рецепт всё ещё может записать очистку.
Поэтому 393 нельзя называть 393 полными 3D-кадрами или draw calls.
Прямые drawless clears и самостоятельные RGB-проходы SurfaceResampler
также не входят в число `OwnedScene::record`; их работа проверяется
отдельными GPU-oracle выше.
Эти physical записи наблюдались в source contexts 5–866; далее маршрут
использовал visual output.

Единственный forced predecessor тоже является пустым clear recipe.
Он записан в событиях 3–5 для bank 2 / picture 4 при запросе bank 1,
потом retired в событии 18. Наблюдатель не увидел чтения его физических
цветовых пикселей ни между этими событиями, ни позднее в окне. Отдельное
visual исполнение того же рецепта в событии 9 не читает этот physical
цвет. Это ограниченное свидетельство отсутствующего потребителя, а не
утверждение о ненаблюдаемом будущем всей игры.

### Сравнение пассивных запусков main и renderer-кандидата

Diagnostic PLAYER собран на `e518a032e`. SHA-256:
`27e2dc1a773dae642f3f2672b8f9cc737b18a3e42406806159322fc2044404cf`.
В receipt проверены те же 248 переиспользованных и 89 заново собранных
compiler artifacts. Между запусками не менялись входы маршрута, настройки
наблюдателя или определение materialization; оба прогона завершили 2220
EE-тиков. Во время обоих CPU/GPU не были заняты параллельной сборкой.

| Наблюдение реального маршрута | main c7 | Кандидат e518 |
|---|---:|---:|
| Прямые physical `OwnedScene::record` | 2295 | 2295 |
| Retained physical `OwnedScene::record` | 393 | 24 |
| Сумма этих physical record calls | 2688 | 2319 |
| Retained replay по запросу RGB24 import | 368 | 0 |
| Принудительный предшественник другого банка | 1 | 0 |
| Непустые snapshot recipes | 23 на Copy | 23 на Draw |
| Materialization на VisualResolve | 1 | 1 |
| Успешный restore-copy готового output | 0 | 0 |
| События observer | 8811 | 6547 |
| Dropped / outside / contextless | 0 / 0 / 0 | 0 / 0 / 0 |
| Acquired / presented / discarded drawable | 1672 / 1672 / 0 | 1568 / 1567 / 1 |
| Failed Present | 0 | 0 |
| Отдельный диагностический gate | PASS | PASS |

**Устранены 369 retained record calls: 368 RGB24 и один forced predecessor.**
Все устранённые рецепты пустые. Их работа по восстановлению очистки
оказалась не нужна перед самостоятельным RGB-проходом либо не имела
наблюдаемого цветового потребителя. Это не 369 полных 3D-сцен, draw calls
или GPU submissions. Настоящие RGB-проходы и необходимые поздние Z clears
не объявляются устранёнными.

По сырым журналам нормализованная последовательность всех 2295 прямых
physical записей совпадает. Также совпадают все оставшиеся 24 retained
рецепта по ordered `(source, picture, time, actioncount)`. Двадцать три
рецепта с одним action исполняются на настоящем Draw вместо раннего Copy;
они не пропущены. Один VisualResolve на source 471 с 38 actions сохранён.
Журнал не содержит всех GPU operands, поэтому совпадение этой
последовательности отдельно не является all-frame pixel oracle.

Visual record calls составили 549 и 489; source pixel reads 150 и 154.
Это разные выборки независимых часов вывода, поэтому эта разница не
приписывается оптимизации. У observer есть дополнительная event lane
около 104 МиБ и ненулевая CPU-стоимость. По этим запускам не измеряется FPS.

В candidate непосредственно измерен один завершённый discard unused
drawable: 1568 = 1567 + 1. Этот новый факт объясняет accounting именно
данного диагностического запуска. Он не меняет исходные FAIL двух
обычных запусков, в которых discard не измерялся.

Все 148 guest checkpoint строки, все 30 изменений ввода и итоговая карта
памяти совпали. Внешние X11 PNG также совпали **побайтно**: 640×360,
169 321 байт, SHA-256
`c3f4ce5a6370b68da064052999d09c746920f69e9bb01f15a48786f3a9717de2`.
На изображении панорама деревни с титром. Снимки получены около EE
frontier 2160 без запроса исходной поверхности у renderer. Точный номер
показанного source frame неизвестен; равенство одного PNG не доказывает
равенство каждого изображения маршрута.

## 9. Отмена private PCM после stop/replacement

Дальнейший разбор музыки выявил самостоятельный дефект исходного main:
уже взятый worker-ом `MusicStream` продолжал готовить private PCM после
удаления своего последнего playback reader. Этот дефект не объявляется
установленной причиной startup gaps из раздела 8.

Oracle использует настоящий audio loader, native ADX decoder и штатные
start/control/reset. Первый header read удерживается gate; payload начинается
за границей 64 КиБ. Пока worker занят этим read, тот же stereo slot получает
новую музыку. Затем header read отпускается. Продвижение следующего запроса
на том же worker доказывает, что старый turn завершился. Любой дополнительный
read старого payload означает подготовку PCM без потребителя.

На неизменённом audio-коде отрицательная проверка replacement завершилась
**FAIL**: старый stream прочитал private payload после замены. SHA-256
исходного `at1_mono_audio.cpp`:
`47804fa0445ba141edf04f5f4f47f7582c258321c6cb0ec0a32c7e92c3614406`.
Отрицательный executable:
`a638ea691a3ba28bff2cdc8b536331baccfbbb2dd8e329f2d46deecb9d847ced`.
Это runtime assertion, а не ошибка компиляции или отсутствие зависимости.

Исправление: `6e9d7ca7eb2dc75a41abddb339a647535145327e`.
Флаг отмены принадлежит самому потоку и проверяется на границах дальнейшей
private подготовки. Уже начатый I/O или текущий render могут завершиться;
shared prefix продолжает публиковать `ready`/`notify`. Pause, музыкальные
команды, размеры buffers, coalescing и refill credits не меняются.

На GCC 14.2.0 с ASan и UBSan прошли **6/6 cases**, 48,79 с со сборкой:

- Stop, replacement и reset во время настоящего in-flight header read.
- Shared prefix, который после отмены нужен следующему cue.
- Освобождённый music chunk возвращает refill без нового mixer poll.
- Stalled voice archive не останавливает независимые music refills.

Каждый новый сценарий сравнивает точные 3×4096 PCM frames следующего
потребителя и следующую позицию после save/restore. Shared-prefix сценарий
является положительной проверкой lifetime; gate мог принадлежать
PrefixLoader, поэтому этот сценарий не выдаётся за принудительный
отрицательный witness входа MusicLoader. LeakSanitizer отключён штатным
fixture; ASan и UBSan включены.

SHA-256 положительного executable:
`8d6e41387ed153cde65cb5c0586c6668d0ea50a6bb4d6283d7a118ed18afae69`.
SHA-256 полного log:
`bea82fc36fa9324943035fb8bdf10b61487bede7b54d8c8aef31761cf2586107`.
Negative/positive source hashes, commands и результаты сохранены в
`audio-cancellation-validation.json` и отдельных frozen receipts.

Воспроизведение без игровых assets:

```bash
CXX=g++ python3 -m pytest -q -s tests/audio/test_native_mono_archive.py \
  -k 'cancelled_music or released_music_chunk or stalled_archive_preserves_music_refills' \
  --basetemp=/absolute/path/to/outside-git-build
```

Параметризованный cancellation case и контроль refill добавлены в
`tests/run_no_game.py`, который уже запускает существующий CI job.
Строгая политика source-only runner не допускает skip/xfail требуемых cases.

## 10. Окончательный PLAYER с отменой MusicStream

После audio-исправления на `6e9d7ca7eb2dc75a41abddb339a647535145327e`
повторно выполнена canonical AOT generation и проверены все 674 source
bindings. Единственный изменившийся относительно e518 source binding
относится к `at1_mono_audio.cpp`; все 194 generated outputs побайтно
совпадают с e518. Renderer, SDK и его shader inputs после GPU-набора
из раздела 7 не менялись.

Окончательный обычный PLAYER имеет SHA-256
`5ceba2f33657a783c2b2dea32551eb14d0ba2295dbab3840682165c74613655e`.
Проверены 335 переиспользованных compiler artifacts; audio TU и PCH
скомпилированы заново. Полный build receipt выдан только после успешной
проверки source/commands/dependency closures. Неудачная попытка сохранить
receipt при нехватке места не использовалась для запуска или доказательства.

Один обычный запуск `retail-audio-smoke` завершил 2220 EE-тиков и прошёл
**неизменённый canonical gate: PASS**. Зафиксированы 1404 acquired и 1404
успешных Present, failed Present 0; все 1813 submissions завершены и
присутствуют в retirement journal. Все 148 guest checkpoint строки,
30 изменений ввода и итоговая карта совпали с предыдущими запусками.
Этот результат не объявляется исправлением прежнего WSI accounting:
старые FAIL сохранены, а расписание независимого вывода различается.

**Аудио по-прежнему не совпадает с baseline.** В этом запуске семь
unavailable music observations находятся на одном начале member 61:
source-audio blocks 21 817–21 823, heartbeat 671, offset 0. Это 224 mixer
frames, около 4,667 мс стартовой неготовности. Ни одного unavailable на
положительной позиции нет. Последующий сдвиг затрагивает 12 618 producer
checksums, P-блоки 21 856–34 473 включительно. Сам набор 55 492 producer
P-позиций относительно F и 41 644 source-selection tuples совпадает с
baseline. Сумма onset gaps не является длительностью всей PCM-разницы.

Отмена старого private decode имеет самостоятельное отрицательное и
положительное доказательство из раздела 9. Она не устранила наблюдаемое
различие startup readiness и не выдаётся за его лечение. Canonical PASS
проверяет свой контракт одного запуска; он не доказывает cross-build PCM
equivalence. Физические часы и стратегия допуска первого audio chunk
в этом PR не менялись для совпадения журнала.

### Финальный census на той же production-ревизии

После окончания обычного запуска собран diagnostic PLAYER на том же
`6e9d7ca7e`, с теми же probes и fresh canonical bindings. SHA-256:
`ecd5b873debeb405625ff492b7e392c5b1966faae47692ccbe38d252c7f60a46`.
Проверены 335 reused artifacts и два новых compile entries, audio TU и PCH.

`retail-audio-demand` завершил 2220 EE-тиков и получил **PASS** в своём
пассивном scope. Журнал содержит 6522 события без dropped, outside или
contextless. Зафиксированы 1450 acquired = 1450 presented + 0 discarded,
failed Present 0; guest checkpoints, pad changes и итоговая карта совпали.

| Завершённая работа | Main c7 | Renderer e518 | Финальный 6e9 |
|---|---:|---:|---:|
| Прямые physical records | 2295 | 2295 | 2295 |
| Retained physical records | 393 | 24 | 24 |
| Пустые retained recipes | 369 | 0 | 0 |
| Настоящие непустые retained recipes | 24 | 24 | 24 |
| Forced predecessor | 1 | 0 | 0 |

Независимая сверка сырых данных подтвердила точное совпадение normalized
direct sequences во всех трёх запусках и всех 24 необходимых nonempty
retained recipes. Сохранены 23 Draw replay с color+depth и один
VisualResolve с color. Исчезнувшая работа не вернулась после audio fix.
Visual records 479 и source-pixel reads 139 приведены только как census
этого запуска; их разница с прежним output schedule не считается ускорением.

Внешний финальный PNG имеет размер 640×360, 169 900 байт, SHA-256
`270dfb507b86f3e033b946e7b9f5c9a121f1db28e5562fc48ceb460107542429`.
Он показывает ту же панораму с титром, но **не совпадает побайтно** с
прежними PNG c7/e518: отличаются 47 530 из 230 400 pixels, средняя
абсолютная разница channel 0,24148/255, максимальная 9/255, bbox
`(80, 0, 560, 360)`. Различие не скрывается под словом «одинаковые».

Снимки не привязаны к одному и тому же displayed sample. Окно внешнего
чтения main охватывало source 2163–2169, e518 2163–2170, final 2162–2167;
все запросы начинались у frontier 2160. Это независимые часы вывода и
неизвестный точный drawable. Поэтому по ним нельзя ни объявить all-frame
pixel equivalence, ни установить причину различия. Точные сравнения при
одинаковых входах и времени выполняются GPU-fixtures разделов 1–7.

## Ограничения

Проверки выполнены на software Vulkan. У llvmpipe нет активного ordered
interlock/storage-target пути; соответствующие аппаратные проверки
не объявляются прошедшими. Windows/AMD GPU и вся кампания не проверены.
Существующие SourceCatchup, часы, cadence, правила пропусков и размеры
кешей не менялись ради результата. По счётчикам fixture нельзя вывести
процент FPS, плавность или задержку пользовательского ввода.
