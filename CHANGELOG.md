# История изменений

## FILEIO, HD lookup и дополнительная проверка объединения

- FILEIO читает точные bytes `AT1PAK01` без временного sector buffer; callback,
  ISO/CDVD и формат состояния сохранены. Дополняет bounded whole-file reader
  и IOPHEAP bulk publication, описанные ниже.
- Типизированные memo-ключи убирают transient strings из HD lookup. Попадание
  в полный кэш больше не очищает его. В отдельном CPU benchmark: median
  101,790 → 18,457 нс, 1 → 0 аллокаций на вызов.
- Production audio/state и GPU-owner CPU fixtures запускаются из checkout;
  официальные WGPU headers закреплены вместе с licenses и hashes.
- Найденный строгим UBSan пустой `memcpy` с null устранён ранними возвратами
  State reader/writer без изменения wire format; 52 state-layout tests прошли.
  CMake source guards требуют System pair даже после удаления обеих копий
  и пересоздания binding.
- Дополнительная составная сводка проверенного кода `d24f31a`:
  **913 passed, 63 skipped, 0 failures/errors** в 64 модулях, отдельно 594 subtests.
  Текущие 11 HD cases и renderer owner, новый native-slice module и SOURCE export
  перепроверены после объединения. Прежний checkpoint `87a30e3` (903/62)
  сохранён; sanitizer-повторы не увеличивают число уникальных cases.
  [Полный отчёт и ограничения](docs/native-first-followup-validation.json).

## 2026-11-16 — нативная подготовка System, DDS intake и IOPHEAP

Продолжение с `17adcf2`, отдельными проверенными коммитами в `main`.

- Штатный draw меню System в checked UI stage использует нативный расчёт
  подсветки, option labels и volume meters существующих шести строк.
  Layout извлекается из точного ELF; оригинальная AOT-функция остаётся fallback.
  1 468 949 состояний совпали по widgets и полному CPU; проверены 15 атомарных
  отказов. Пункт «Настройки ПК» и новая навигация пока не добавлены.
- Общий decoder структуры System обслуживает inspector и instrumenter.
  Native source/mirrors/CMake, module ownership и receipts проверяются в build,
  SOURCE и PLAYER. Portable `--aot` генерирует настоящий источник до тестов,
  обеспечивая differential и все одиннадцать стадий instrumentation.
- HD DDS читаются сразу в базовые BC blocks итогового кэша. Удалён буфер полного
  файла; неиспользуемый mip payload явно не читается. Полная форма/длина DDS,
  приоритет локализации, VRAM/CLUT и fallback сохраняются. На BC3 4096² пик
  C++ allocations во время lookup: 39 156 027 → 16 785 599 байт; median холодного
  lookup при тёплом OS cache: 39.717 → 11.735 ms. Это не игровой FPS или RSS.
- `sceSifLoadIopHeap` переиспользует существующий bulk RAM writer вместо отдельного
  побайтового цикла, сохраняя 64-КиБ публикацию, mirrored RAM и uint32 wrap.
  Исключение чтения теперь закрывает fd; guest filename читается bounded helper.
  Median компонента копирования 64 KiB: 25.853 → 1.808 µs, без файлового I/O/RPC.
- SOURCE сохраняет vendored LICENSE/COPYING/COPYRIGHT/NOTICE с текстовыми
  суффиксами. Исправлена подтверждённая потеря `LICENSE.MIT` и
  `LICENSE.BSD-3-Clause` у включённых WGPU headers; запреты игровых/private
  файлов остаются. Actual SOURCE export/readback проверил 1 140 файлов.

Полный portable `--aot` прогон на `d1ed8a1`: **890 passed, 62 skipped, 0 failures/errors**;
63 модуля, 21 явно исключённый модуль и один исключённый тест. Новые runtime
consumers затем перепроверены в строгом ASan/UBSan-режиме, описанном ниже. Подробные границы,
измерения и текущая сводка находятся в [состоянии архитектуры](docs/native-first-status.md),
[System](docs/native-system-menu.md), [DDS](docs/hd-dds-intake.md) и
[IOPHEAP](docs/native-file-io.md). Полный Windows/игровой/GPU прогон требует
полного game-data и поддерживаемого toolchain; новую PLAYER-сборку этот этап
не объявляет выпущенной.

### Совмещённое продолжение из параллельных коммитов

- Native System differential дополнительно исполняет original AOT fallback при
  бюджетах 0/32/64, проверяет настоящий yield и resume на исходном label, затем
  полное равенство CPU/widgets и возвращение к штатному caller.
- После потокового DDS intake проверка fixed budget и pinned cache перенесена
  перед выделением и чтением base payload. Добавлен `dds_read_bytes` и реальные
  проверки изменения файла во время выделения, отказа памяти и повторного
  запроса; сохранены исходные mip/format и GPU-owner проверки.
- Выделение служебной записи HD-кэша перенесено до чтения и вытеснения. Отказ
  `std::bad_alloc` больше не оставляет неверный `cachebytes` и не теряет прежние
  изображения; проверяются все выделения cache admission и успешный повтор.
- Добавлен воспроизводимый Linux A/B для отказа HD-кэша на точных ревизиях.
  Для синтетического DDS 4096² чтения вокруг lookup уменьшились с 16 785 407
  до 8 191 байта, peak RSS — примерно на 16 MiB. Это сравнение загрузчика
  с уже потоковой базой, без выводов об игровых FPS или физическом disk I/O.
- Общий bounded whole-file reader обслуживает настоящий загрузчик IOP-модулей
  и SIF LOADFILE. Для `AT1PAK01` читает точные file bytes, сохраняя отдельные
  соглашения legacy consumers об ошибках и sector padding. Production CPU
  fixtures проверяют модульный reader, загрузку ELF/section и отказ до записи
  guest RAM; объединённый набор с IOPHEAP — 18 успешных сценариев.
- SOURCE export сохраняет исходные `LICENSE`, `LICENCE`, `COPYING` и `NOTICE`
  с суффиксами в project dependencies. Ранее фильтр расширений исключал лицензии
  vendored WebGPU headers, хотя сами headers попадали в архив. Проверка экспортирует
  и повторно читает настоящий SOURCE ZIP с независимыми fixtures.
- Проверки native resource/audio pipeline включены в portable runner: текущий
  runtime, свежий реальный AOT и комплектный resource blob заменяют приватные
  пути. Все 11 преобразований и проверки build/export выполняются; настоящий
  исторический Windows cache остаётся отдельным явным prerequisite.

### Строгая проверка объединённого дерева

- Сохранены входящие изменения `main`, включая zero-size guards в state
  reader/writer и требование System sources, на которые ссылается CMake,
  даже при удалении обеих копий и перепривязке receipts.
- DDS mutation regression теперь работает при cache budget ровно под candidate
  и unpinned resident. Отказ сохраняет его identity и не читает DDS повторно;
  контрольный успешный admission действительно вызывает eviction.
- Все три sanitizer launcher используют `-fno-sanitize-recover=all`.
  Строгий повтор выявил скрывавшийся recovery-режимом `memcpy(nullptr, ..., 0)`
  при восстановлении пустого `File.memory`. Guards устраняют этот вызов,
  не меняя serialized bytes. Старые exit-code-only результаты явно уточнены.
- Объединённые проверки: 117 passed с новой генерацией AOT; затем 257 passed /
  23 skipped для build/export bindings и 52 passed для state layout.
  Строгие System/DDS/I/O suites: 1 / 10 / 18 тестов, без отказов и пропусков.
  Это перекрывающиеся наборы, их нельзя суммировать как уникальные тесты.
- Финальный SOURCE QA на `87a30e3`: 1 142 файла; membership/CRC/SHA и независимое
  сравнение 1 006 исходных файлов прошли. Финальная документация появилась после
  capture; новый PLAYER и игровая приёмка не объявляются.

Подробные pins, успешные и исходно падавшие проверки, границы mocks и архивная
проверка: [интеграционный отчёт](docs/native-first-integration-2026-11-16.json).
Параллельный [отчёт IO/cache](docs/native-first-io-cache-validation.json)
фиксирует отдельный полный прогон **900 passed / 62 skipped** и собственную
проверку объединения. Он сохранён отдельно от полного прогона `d1ed8a1` выше.

### Независимая проверка после PR #1

На merged DDS повторно прошли 11 обычных и 11 строгих sanitizer tests;
наблюдены 10 351 C++ checks и 23 injected allocation failures с успешным retry.
Текущий portable native-slice fixture на `d24f31a` прошёл 9 tests с одним
явным historical-cache skip. Первоначально два export cases выявили неполный
System source closure; принят уже опубликованный upstream fix `1678e7d`,
production guards сохранены. Подробности и исходные failed результаты:
[отчёт PR #1](docs/native-first-pr1-integration-2026-11-16.json).

## Native-first: ресурсы, проверяемые исходники и presentation

Основа этой итерации — `3a107ea3975b79aacb68fef6d25dc55901226a66`
(импорт V16.4-dev5). Изменения внесены поверх базы отдельными коммитами.
Подробная граница нативных и совместимых путей описана в
[состоянии архитектуры](docs/native-first-status.md).

### Ресурсы и HD

- Исправлена постоянная блокировка HD-текстуры после временного отказа кэша:
  загрузка повторяется после освобождения удерживаемых изображений, без повторного
  I/O при прежнем дефиците. Неудачная попытка не вытесняет кэш частично.
- Выбор DDS объединён в resolver с приоритетом локализации, исправлений и HD.
  Путь и слой выбранного файла сохраняются вместе с загруженным изображением.
- Пакет нативных TIM2 больше не ограничен девятью записями в C++.
  Профиль ELF и receipt производителя генерируют общий manifest. Штатный пакет
  `fonts.at1res` сохранён побайтно.
- Добавлены обнаружение FP descriptors, каталог с устойчивыми AssetId и выбор
  состава пакета через producer. Неизвестные ресурсы сохраняют исходный loader.
- Сохранены оригинальные allocator, continuation, владение памятью, state-v12,
  TIM2/CLUT/VRAM и GS. Связь исходного ресурса с GPU draw остаётся неподтверждённой.

### Настройки и UI

- Launcher и quickmenu используют общий список presentation caps, включая
  60/120/165/200/240 FPS. Частота исходной симуляции не меняется.
- В host telemetry добавлены median/p99 и число интервалов в ограниченном окне.
  Сравнение captures больше не зависит от фиксированного диапазона сцены.
- UI instrumentation проверяет общий профиль и реальные ELF PT_LOAD mappings.
  Граница памяти ELF, включая BSS, проверяется и для ресурсного allocator.
- Восстановлены привязки retail-меню «Система»: selector, dispatch, widgets,
  update, draw и cleanup. Пункт «Настройки ПК» **ещё не добавлен**; quickmenu
  не считается завершённой интеграцией штатного меню.

### Сборка и экспорт

- Явно выбранный повреждённый game cache отклоняется вместо скрытой пересборки.
  После компиляции повторно проверяются зафиксированные входы преобразований.
- Новый source-tree binding учитывает все scoped исходники runtime/GS,
  различая полный состав и фактические изменения относительно Git HEAD.
- Instrumentation, build и export связывают profile, generated header, выбранный
  пакет и зависимости producer. Канонические и staged native-файлы проверяются
  вместе; несовместимые версии и устаревшие receipts отклоняются.
- SOURCE readback проверяет весь заявленный состав runtime/GS, строгую схему
  UI-профиля и обязательные зависимости. Исправлена коллизия уже существующих
  `SOURCE-BUILD.md`/`NOTICES.md` с создаваемыми документами архива.
- Добавлен переносимый runner с отдельными рабочими каталогами и явным учётом
  недоступных проверок. Режим `--aot` использует production bootstrap entries
  и проверяет тела оригинального loader/allocator после реальной генерации.

### Проверка и ограничения

Выполнены компонентные C++/Python проверки, ASan/UBSan для изменённых ресурсных
consumers, генерация реального EE AOT, сравнение преобразований и SOURCE export.
Команды и область проверки: [portable-validation.md](docs/portable-validation.md).
Итоговый результат: [native-first-validation.json](docs/native-first-validation.json).

Полный Windows PLAYER и игровые/GPU-сценарии этой итерации не запускались.
Новых измерений игрового FPS, CPU/GPU frame time или памяти нет. Для приёмки
нужны полный игровой набор и поддерживаемое окружение Clang/Windows/WGPU.
Исторические игровые результаты из README относятся к прежним версиям.
