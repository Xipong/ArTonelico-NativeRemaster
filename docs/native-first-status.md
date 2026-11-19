> Historical checkpoint: this document records its original revision. The current supported build and removed routes are described in [native-only-pipeline.md](native-only-pipeline.md). Commands for retired backends below are not current instructions.

# Native-first: состояние архитектуры

## Проверенный снимок `main`: native consumers, 2026-11-16

Общий LZR-декодер подключён к реальному retail AOT, прямые проверенные PAK spans
доходят до семи IOP/EE consumers, active SPU2 использует независимые ADPCM/PCM
kernels, 12 sysclib handlers работают с bounded RAM, native UI передаётся
компактными pixel records. Исправлены reset/savestate reverb и GCC14 atomics.
В общем снимке сохранены parallel PC-page density2 и preview countdown.

Последующий parallel glyph-atlas consumer и IOP descriptor restore отдельно
проверены на `9fb1062`: 1 080 offscreen GPU cases, 7 UI pytest cases и 19 IOP
pytest cases прошли. PC-page теперь передаёт glyph quads; sparse pixel records
сохранены для растрового пути. Windows test marker синхронизирован с общим
fixture в `528d23f`. Более поздние `cf7dc47`/`ffd12f4` сохранены в `main`, но не
входили в эти законченные прогоны. Полные границы каждого снимка — в отчёте ниже.

Проверенный code snapshot: `a08397d38b9a5f91254735b3a8db0b1823068f0f`.
Целевые проверки: **364 passed, 8 explicit skips**, 373 LZR differential cases,
720 настоящих offscreen WGSL cases. Новый Windows PLAYER и полный игровой прогон
в этой итерации не выполнены; GS/VU/IOP/IPU/ADX и AOT campaign остаются частично
compatibility. Подробности, измерения, savestate compatibility и оставшиеся
границы — в [отчёте](native-port-kernels-2026-11-16.md) и
[JSON-сводке](native-port-kernels-validation-2026-11-16.json).

## Историческая ветка `native-first-engine` от `0f24fe2`

Добавлены штатная седьмая строка System и PC child-page, общий host settings
consumer, независимый SDL/WGPU presenter, source-ID → upload/CLUT → renderer
consumer и bulk-публикация `ioman read`. Реальные Windows-прогоны и границы
описаны в [отчёте текущей итерации](native-first-engine-report.md).
Подписи новой страницы пока латинские; прямой native 2D/3D renderer и замена
SPU2/ADX/FMV не заявляются. Оригинальная AOT-логика и compatibility fallback
сохранены. Launcher больше не открывает старый PC overlay при запуске; F1
остаётся отладочным входом.

## Исторический снимок до текущей итерации

Ниже сохранён прежний отчёт по `17adcf2`/`d24f31a`/`d2674fe` и его собственные
замеры. Утверждения об отсутствовавшей PC-странице и игровом прогоне относятся
к тому снимку, а не к текущей ветке. Количества разных контрольных точек не складываются.

Итерация поверх `17adcf2` добавила нативную подготовку шести штатных widgets
System, прямое чтение DDS в итоговый кэш и bulk-публикацию файлов IOPHEAP.
При объединении сохранены проверка DDS admission до чтения payload и общий
bounded reader для IOP-модулей и SIF LOADFILE. Связанные прежние изменения:
[native-first-io-cache.md](native-first-io-cache.md).

## Дополнительная сводка CPU/AOT проверок

Отдельная сводка по последним принятым результатам каждого модуля на коде
`d24f31a`: **913 passed, 63 skipped, 0 failures/errors** в 64 модулях;
**594 успешных subtests** учитываются отдельно. В 53 модулях есть выполненные
cases, 11 полностью пропущены; 20 модулей и один video case исключены явно.
Это составной итог, а не новый единый rebuild всех зависимых fixtures.
Предыдущий снимок `87a30e3` и его исходные неуспешные запуски сохранены отдельно.

После объединения повторены текущие HD overrides и полный renderer owner,
а также вновь включённый native-slice module:

| Проверка | Результат | Граница |
| --- | --- | --- |
| HD overrides/cache | 11 passed; 10 488 C++ checks; тот же набор под строгими ASan/UBSan | 13 failure/retry points в пустом кэше и 12 с resident images; частичных вытеснений нет |
| Renderer HD owner | 8 passed, 1 skipped, 6 subtests; 55 424 независимых C++ checks | Текущие production bytes и fake WGPU API; внешний HD-пак не предоставлен |
| Resource/audio build-export pipeline | 9 passed, 1 historical-cache skip | 11 реальных transforms, source/receipt mutants, System pair и resource manifest; Windows compile/link моделируются |
| AOT и игровые входы | 76 source pins, 180 файлов генерации и original ELF/fonts совпали | Проверенный translator повторно использован для свежей owned translation |
| SOURCE export | 1 148 файлов, 14 119 461 байт; membership/CRC/SHA-256 прошли | Код `d24f31a`, native mirrors и licenses; снимок до финальных отчётных правок |

Полные source hashes, команды, пропуски и выбор результатов приведены в
[native-first-followup-validation.json](native-first-followup-validation.json).
Allocation sweep считает реально наблюдавшиеся точки выделения; его числа
относятся к этому запуску. Другие отчёты сохраняют собственные результаты.
Последующее объединение документации `d2674fe` не меняет код и тестовые sources.
Игровой/GPU-прогон, новая PC-страница и визуальная приёмка остаются невыполненными.

Прямой FILEIO исключает sector staging для native-пакета. Типизированные HD
memo-ключи убирают временные строки из горячего lookup: в отдельном измерении
median 101,790 → 18,457 нс и 1 → 0 аллокаций. Это CPU microbenchmark, без вывода
об игровом FPS. Методика: [hd-lookup-cache.md](hd-lookup-cache.md).

## Подсистемы и реальные потребители

| Подсистема | Что было в базе | Что изменено сейчас | Сохраняемая граница |
| --- | --- | --- | --- |
| Ресурсы | Нативное чтение готового пакета девяти шрифтов через AOT loader | Профиль источника, генерируемый manifest, пакеты переменного состава, индекс имён и строгий reader | Реальный `Session::prepare/finish`; оригинальный allocator, время жизни и последующая обработка TIM2 сохранены |
| Каталог ресурсов | Чтение ELF/RPK/FP/LZR | Обнаружение FP по проверенным ELF descriptors, устойчивый AssetId, исходные индексы и хеши в receipt | Producer и CLI используют общий каталог; связь исходного AssetId с GPU пока `unresolved` |
| HD и локализованные текстуры | Точные ключи с учётом GS, DDS reader, кэш, русские замены | Общий resolver, приоритеты и типизированные memo-ключи; DDS blocks читаются сразу в итоговый кэш; budget и metadata admission проверяются до payload/eviction | Рабочий `at1::hd::Consumer` в WGPU GS renderer; прежние VRAM/CLUT, cache ownership и GS fallback |
| UI | Русские text observers, host quickmenu и восстановленный System | В checked UI stage оригинальный System draw использует нативный расчёт подсветки и значений шести строк | Исходная AOT-функция остаётся fallback; навигация, изменение настроек и GS draw сохраняют владельцев; PC-пункт не установлен |
| Presentation | Ограничитель host presentation и settings backend | Общие presets launcher/quickmenu; median/p95/p99 и ограниченное окно измерений | Ограничитель не ускоряет EE/SPU и не создаёт дополнительные кадры анимации |
| Сборка и экспорт | AOT receipts, копии native sources в runtime, проверки кэша | Полные source bindings, System producer/mirrors/CMake; SOURCE сохраняет лицензии vendored headers | Проверяются фактический состав исходников и последовательность преобразований; отсутствующие SDK не подменяются |
| Файловая система | `AT1PAK01`, host reader и старый путь ISO | Точные байтовые чтения, общий reader модулей/LOADFILE; IOPHEAP использует bulk RAM writer и закрывает fd при исключениях | Сохранены LBA/ISO9660, IOP/RPC, 64-КиБ публикация по успешно завершённым chunks и mirrored RAM |
| Звук и видео | Нативный ADX decoder, пассивная трассировка музыки и compatibility consumers | Новых замен audio/video в этой итерации нет | События музыки, SPU2/IOP, FMV и синхронизация требуют отдельной игровой приёмки |

Ресурсный consumer уже заменял гостевые чтение и декомпрессию выбранных данных
готовыми host-данными. Теперь его состав задаёт проверяемый manifest. Новый каталог
и resolver обслуживают действующие producer и renderer; второй resource runtime
не добавлен. GS, VU, IOP, SPU2 и связанное аппаратное поведение сохраняются
там, где замена ещё не подтверждена.

## Ресурсы: источник, пакет, оригинальный loader

`config/native-resource-profile.json` хранит привязки текущего `SLPS_256.04`:
ELF digest, FP descriptors, инструкции и AOT тела loader/allocator, ABI стека.
`tools/game_source_bindings.py::ElfImage` проверяет ELF32/MIPS и реальные
`PT_LOAD`; общий перевод гостевого адреса в файловое смещение исключает
предположение о постоянном offset. Нижняя граница выделений сверяется с концом segments.

`tools/asset_registry.py`, `tools/artonelico_resources.py` и
`tools/build_native_resources.py` используют эти сведения для поиска ресурсов,
выбора элементов FP и сверки декодированных TIM2 с независимыми эталонами.
Receipt связывает путь и архивное происхождение, исходные индексы/секторы,
SHA-256 сжатых/декодированных данных и смещения в результирующем пакете.
AssetId зависит от исходного пути и вложенности архивов, а не от VRAM или пикселей замены.

`tools/resource_profile.py` генерирует `native/at1_resource_manifest.hpp`.
Дополнительный `config/native-resource-package.json` является явным входом сборки:
его установка требует соответствующего header, копии в runtime и новой сборки.
Runtime не читает этот JSON и не доверяет хешу из файла рядом с произвольным пакетом.
Пакет по умолчанию остаётся прежним: девять шрифтов, **159008 байт**, SHA-256
`b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071`.

`native/at1_native_resources.cpp/.hpp` проверяет весь пакет до выделений,
затем независимо проверяет размеры, повторы имён, пересечения, хеши данных,
зарезервированные поля и структуру TIM2. Индекс имён заменяет фиксированный обход девяти
элементов. Подходящее логическое имя получает готовые данные через существующий
AOT hook, оригинальное выделение в памяти игры и проверенное продолжение функции.

| Условие | Поведение |
| --- | --- |
| Неизвестное имя или явный raw `.lzr` | Оригинальный loader без нативного перехвата |
| Нет подходящего пакета либо загруженный ELF не поддержан | Оригинальный loader |
| Штатный allocator завершён, но frame/output/destination расходятся с ожидаемым запросом | Явная ошибка; повторное выделение не выполняется |
| Незавершённый запрос в state относится к другому пакету | Отказ восстановления; старый формат state отключает перехват до cold reset |

Формат пакета `AT1RES01` и state-v12 сохранены. Загрузка TIM2, CLUT, VRAM и отрисовка
остаются в compatibility runtime. Исходные игровые файлы и пользовательские
сохранения не переписывались. Подробности: [native-resource-manifests.md](native-resource-manifests.md).

## HD: приоритеты и восстановление кэша

`native/at1_hd_textures.cpp/.hpp` и их копии в runtime содержат единый resolver.
Приоритет точного ключа: локализованная графика → исправления → пользовательский HD
→ оригинальная отрисовка GS. Новый необязательный каталог — `PS2_AT1_TEXTURE_FIXES_ROOT`.
Тот же ключ в разных слоях допустим; повтор нормализованного имени внутри слоя
отклоняется. Новый DDS с известным точным ключом не требует новой ветки C++.

После выбора слоя ошибка его DDS или отказ помещения в кэш возвращает оригинальный draw.
Нижний слой при этом не подставляется: отсутствие перевода не маскируется
чужой HD-картинкой. `override_source(key)` и загруженный `Image` сохраняют слой
и путь; это происхождение замены, без предположений о её исходном TIM2.

Временная занятость кэша внешними владельцами больше не превращается в постоянный
`bad_dds`. Запоминается требуемый объём; после освобождения удерживаемых изображений
lookup повторяет загрузку. Пока освобождения нет, повторного файлового I/O нет.
Перед вытеснением проверяется весь доступный объём: невозможная загрузка не очищает
кэш частично. Ошибочные DDS и превышение фиксированного бюджета сохраняют
отдельные отказы до reconfigure. Подробности: [texture-overrides.md](texture-overrides.md).

Файловый DDS consumer теперь проверяет заголовок и полный размер mip-chain через
один открытый файл, читает только используемый базовый BC-уровень в `Image::blocks`
и снова проверяет размер до публикации. Memory parser использует тот же validator.
Усечённые mip tails и дополнительные байты по-прежнему отклоняются. Нативные BC
sampling, GPU arena, ключи и CLUT не менялись. На синтетическом BC3 4096² пик
запрошенной C++-памяти при lookup снизился **39 156 027 → 16 785 599 байт**;
median холодного lookup при тёплом OS cache — **39.717 → 11.735 ms**.
Это компонентный замер с девятью чередующимися запусками на общей машине,
без вывода об игровом FPS, RSS или физическом дисковом I/O.
Эти samples относятся к streaming-срезу `4ff8af1`. Следующее изменение проверяет
fixed budget и pinned ownership до выделения/чтения payload; eviction выполняется
только после успешного чтения и повторной проверки размера. Изменение файла
не вытесняет resident даже при cache budget ровно под candidate. `dds_read_bytes`
считает байты stream reads, а не физический I/O.
Метаданные map выделяются внутри `bad_alloc`-границы до чтения, eviction и
учёта памяти. При отказе удаляется незавершённая запись; residents сохраняются.
Отдельный [benchmark отказа admission](hd-cache-admission-benchmark.md) содержит
сравнение syscall reads и process peak RSS на закреплённых ревизиях.
Методика и результаты: [hd-dds-intake.md](hd-dds-intake.md).

## Штатное меню и presentation

Инспектор проверил retail путь к «Система»: action ID 11, шестистрочный selector,
dispatch/update/highlight/draw/cleanup и шаблон widgets из 47 записей.
`settings_entry_installed` остаётся **`false`**. Изменение числа строк selector
само по себе не добавляет седьмой пункт: нужны согласованные widgets, update и lifetime.
При использовании checked UI stage оригинальный draw вызывает
`ps2::at1_system_menu::prepare` вместо выполнения полной AOT-функции подготовки.
Обычный `at1::system_menu::prepare` принимает
значения и layout без CPU/GS/гостевых адресов; отдельная граница допускает
проверенного владельца, восстанавливает регистры и списывает ровно 205 исходных
инструкций. Layout извлекается из проверенного ELF; ELF и полные тела исходной
и AOT-функции привязаны хешами. Низкий budget, memory watch, неизвестные владелец/таблицы/значения
возвращают выполнение исходной функции без частичного изменения RAM или CPU.
Проверены **1 468 949** состояний против настоящего AOT и 15 атомарных отказов.
Три дополнительных случая проверяют yield/resume неизменённого AOT при budget
0/32/64. Dispatch и callback scheduler в этом fixture моделируются; реальные
события runtime, refill budget и переключение потоков в него не входят.
Ускорение подготовки меню не установлено; отдельная PC-страница остаётся задачей.

Существующий backend сохраняет применение, подтверждение, откат и запись INI.
Launcher и debug quickmenu используют общие лимиты presentation:
**30, 60, 90, 120, 144, 165, 200, 240 и 0 (без ограничения)**.
Применение настроек остаётся через существующий backend; отдельной штатной
страницы PC settings пока нет. Лимит 240 не означает 240 уникальных игровых кадров
или выбор режима монитора 240 Гц. Независимая анимация/интерполяция не добавлена.

Host telemetry вычисляет median/p95/p99/max по последним максимум 240 успешным
интервалам presentation; число измерений выводится отдельно. Общие счётчики
EE/present/fail/cap сохранены. Эти интервалы не являются временем выполнения GPU.
`tools/compare_frame_timing.py` сравнивает записи с одинаковыми номерами игровых кадров;
без `--range` рассматривает всю запись вместо фиксированных номеров сцены.
См. [native-system-menu.md](native-system-menu.md) и [presentation-timing.md](presentation-timing.md).

## Файловые consumers

Общий `disc::read_file` обслуживает загрузчик IOP-модулей в `iop/cdvd.cpp` и
SIF LOADFILE в `iop/sif.cpp`. Для native PAK читает точный размер файла в локальный
буфер и передаёт его caller только после полного успеха. Legacy sector padding
и различия обработки ошибок у двух consumers сохранены; прежний лимит каждого
caller проверяется до выделения. Нового файлового индекса или кэша не добавлено.

Реальный `sceSifLoadIopHeap` в `iop/sif.cpp` публикует каждый успешно прочитанный
64-КиБ блок через существующий `iop::put_ram`: `memcpy` для непрерывной памяти,
прежний mirrored путь на границе RAM. При CRC/short-read исключении предыдущие
успешные chunks сохраняются, сбойный chunk не публикуется, fd закрывается.
Имя файла читает существующий bounded EE reader. В отдельном сравнении
компонента копирования median составил **25.853 → 1.808 µs на 64 KiB**;
файловый I/O, RPC timing, декодирование аудио и кадры в замер не входят.
IOPHEAP остаётся compatibility consumer звуковых банков/sequence-файлов;
нового нативного звукового движка здесь нет. См. [native-file-io.md](native-file-io.md).

## Сборочные границы и устранённый хардкод

- Размер/число ресурсов, координаты источника и loader ABI вынесены из отдельных
  литералов в проверяемый профиль и генерируемый header; default blob не изменён.
- UI instrumenter использует общий профиль и `ElfImage` вместо собственной
  таблицы guard addresses и постоянного VA offset. Привязанные к версии C++ observers
  сохраняются: дополнительный JSON не является портом на другую ревизию игры.
- Список presentation presets общий для двух действующих интерфейсов.
- Нативный расчёт System не содержит retail VA или texture IDs: operand layout
  генерируется из проверенного тела функции; версионные pins и аппаратный
  instruction budget остаются в binding. Inspector и instrumenter используют
  общий decoder вместо двух реализаций правил структуры меню.
- Полный список зависимостей native/resources разделяют instrumenter, build и export.
  Канонические headers и копии в runtime проверяются вместе с выбранным receipt.
- `tools/source_tree_binding.py` фиксирует полный состав выбранного дерева runtime/GS.
  Закоммиченный модуль остаётся зависимостью, даже когда его нет в Git diff.

Аппаратные константы, проверенные адреса текущей версии и ограничения parser/cache
сохранены. Ошибочный явно выбранный game cache теперь отклоняется; исходники,
компилятор и сведения о сборке повторно проверяются. SOURCE archive включает нужные
profiles/tools/headers и проверяет полный состав исходников. См.
[source-bindings.md](source-bindings.md) и [portable-package.md](portable-package.md).

## Предыдущая приёмка resource/presentation этапа

Следующая таблица сохраняет результаты предыдущего этапа; она не является
сводкой новых System/DDS/IOPHEAP изменений. Новая воспроизводимая проверка
описана отдельно ниже.

| Проверка | Полученный результат | Область доказательства |
| --- | --- | --- |
| Финальный portable runner | **745 passed, 67 skipped, 0 failures/errors**; 468 успешных subtests | 53 выбранных модуля: 41 с выполненными тестами, 12 полностью пропущены; ещё 29 модулей и 2 отдельных теста исключены по перечисленным prerequisites |
| Resource manifest/reader/Session | 10 тестов; 802 проверки C++; настоящий default blob и независимые пакеты 1/2/12 ресурсов | Реальный C++ reader, повреждённые метаданные, fallback, pending/state; completion allocator моделируется в изолированной RAM |
| HD resolver/cache | 6 тестов; 3658 проверок C++; тот же набор под ASan/UBSan | Рабочий parser/consumer, приоритеты, повтор загрузки, владение и синтетические T8/CLUT |
| Санитайзеры ресурсов | Основной набор reader/Session прошёл ASan/UBSan | CPU memory/undefined behavior; LeakSanitizer в этой среде отключён |
| ELF/UI и source-tree bindings | 15 + 14 тестов, соответственно 17 + 9 subtests | Реальный retail ELF, повреждённые/синтетические fixtures, хеши, состав исходников |
| EE translator с bootstrap seeds | Собран из исходников; 179 generated files совпали с production raw AOT | Одинаковые seeds, хеши тел loader/allocator и direct-entry mappings |
| Resource AOT transform | Сгенерированный production unit побайтно равен прежнему transform | Оригинальные allocator ABI, prologue, continuation, fallback и epilogue сохранены |
| UI AOT transform | Реальные text→UI stages; обратное преобразование восстановило вход побайтно | Изменён только `unit_000C.cpp`; delegated observers сохранены |
| SOURCE и выбранный пакет | Export/verify прошли; отсутствие receipt, неправильный pin и изменение метаданных отклонены | Согласованность source archive и сборочного выбора, без запуска игры |
| Presentation | Portable-проверки presets, смены лимита, pacing и ограниченной статистики прошли | Синтетическое время; без сравнения игрового FPS |
| JP/RU, HD, меню, бой, FMV, звук, saves | Игровая/GPU приёмка этой итерации не выполнена | Нет заключения о визуальных регрессиях, ускорении CPU/GPU или экономии памяти |

Итоговый отчёт с количеством тестов, хешами AOT, списком исключений и результатом
SOURCE export сохранён в [native-first-validation.json](native-first-validation.json).
Воспроизведение записывает `summary.json`, `pytest.log` и `results.xml` по
[portable-validation.md](portable-validation.md). В текущей среде отсутствуют
полный RPK/ISO и подготовленное Windows/WGPU окружение для полного игрового
прогона; успешные CPU tests и генерация AOT не заменяют такую приёмку.

## Проверка итерации 2026-11-16

Итоговая проверка исходников `d1ed8a1` прошла. Машиночитаемая
[сводка](native-first-validation-2026-11-16.json) содержит все suites, причины
исключений/пропусков, хеши изменённых исходников и журналов, AOT/source bindings,
реальные component samples и readback SOURCE archive.

| Проверка | Результат | Граница доказательства |
| --- | --- | --- |
| Общий portable runner с `--aot` | **890 passed, 62 skipped, 0 failures/errors** | 63 модуля: 52 с выполненными тестами, 11 полностью skipped; 21 дополнительный модуль и один тест исключены по явным prerequisites |
| Production-seeded EE translator | Собран из исходников; 178 C++ файлов, `.init`/`.fini` seeds и resource source bindings проверены | Генерация настоящего AOT; полного runtime/Windows link нет |
| Полная instrumentation composition | Все 11 стадий прошли, 2 теста без skips | Сохраняются настоящие text/UI/pointer/name/resource/audio hooks; новая System injection присутствует ровно один раз |
| System differential | **1 468 949** совпадений, 15 атомарных отказов, 5 minimum-budget edge cases | Полный CPU и widgets против неизменённого actual AOT, включая instruction charge; нет новой PC-страницы или GPU capture |
| DDS/HD | 9 override/intake tests; production GPU-owner CPU и независимый Pillow/CPU/WGSL набор пройдены | Поддерживаемые DDS, источник/CLUT, cache ownership, sampling и fallback; оригинальный HD-pack sample отсутствует |
| FILEIO/IOPHEAP | 10 tests, 29 558 C++ checks | Native/raw читатели, полная IOP RAM, wrap, частичные ошибки и fd lifetime; RPC scheduler и воспроизведение звука не запускаются |
| Первоначальные ASan/UBSan | Процессы завершились успешно, но UBSan recovery не был запрещён | Это не строгая чистая приёмка: последующий запуск обнаружил null empty-span в state reader. Исправление и строгие повторные проверки описаны ниже; исходные результаты не подменены |
| Формат состояния | 52 проверки прошли | CPU state compatibility; не прохождение сохранённой игры |
| SOURCE exporter | 86 tests; настоящий ZIP из **1 140 файлов** прошёл membership/CRC/SHA и независимый readback | 311 runtime +378 GS source files; System/DDS/IOPHEAP и реальные WGPU лицензии побайтно совпали; игровых данных и generated units в ZIP нет |

SOURCE capture выполнен на `a57e21a` с точным исправлением notices, затем
опубликованным как `d1ed8a1`; индивидуальные source hashes совпадают с прошедшим
полную проверку деревом. Финальные изменения документации появились позднее
этого временного QA-архива. Сам архив не является новым PLAYER-релизом.

## Проверка после объединения параллельных изменений

Входящие коммиты `main` сохранены и проверены отдельно. Полный результат
**890 passed** выше относится к `d1ed8a1`; он не переименован в полный прогон
более позднего дерева. [Интеграционный отчёт](native-first-integration-2026-11-16.json)
связывает следующие результаты с изменёнными исходниками вплоть до `87a30e3`:

| Проверка | Результат | Область |
| --- | --- | --- |
| AOT и пять затронутых portable suites | **117 passed, 0 skipped** | Новая генерация actual AOT, 11 стадий composition, System, DDS, FILEIO/LOADFILE/IOPHEAP и экспорт на production-коде `bd16fc4` |
| Build/export после усиления CMake binding | **257 passed, 23 skipped** | 192 случая build suite, из них 23 недоступны по явным prerequisites; 88 package tests без пропусков |
| State layout после empty-span guards | **52 passed** | Сохранение прежнего формата состояния; не проверка пользовательских saves в игре |
| System, строгий ASan/UBSan | **1 тест; 1 468 949 состояний, 15 отказов, 3 yield/resume** | Полные CPU/widgets; dispatch и scheduler callback моделируются |
| DDS, обычный и строгий ASan/UBSan | **10 tests / 8 567 C++ checks** в каждом | Включая 1 253 intake checks и необходимое eviction pressure при изменении файла |
| I/O, строгий ASan/UBSan | **18 tests / 29 713 C++ checks** | Реальные file/module/LOADFILE/IOPHEAP functions, CRC/extent errors и file-state roundtrip |
| Production GPU owner, CPU harness | **8 passed, 1 optional-pack skip** | Fake WGPU C API; production DDS/GPU inputs оставались неизменны, широкий fingerprint отдельно отметил изменение неиспользуемого test launcher |
| SOURCE QA на `87a30e3` | **1 142 файла**, 1 006 исходников побайтно сверены | 311 runtime +378 GS files; membership/CRC/SHA, mirrors, notices, empty-span guards и strict flags подтверждены |

Эти проверки перекрываются; их количества не складываются в число уникальных
тестов. На этой контрольной точке private retail pipeline оставался вне portable selection;
после PR #1 текущий pipeline проверяется на portable fixtures, как описано ниже. Финальная
документация и этот интеграционный JSON появились после SOURCE capture;
SHA-256 QA-архива — `e97fa2c35241bd9355d2aa4e6369d1da8d039bddc75b88cd43d01d2997291e72`.
Он не является новым PLAYER-релизом.

Строгий UBSan выявил реальную ранее скрывавшуюся ошибку: восстановление пустого
`File.memory` вызывало `memcpy(nullptr, ..., 0)` в state reader. Входящий
`ecb328b` добавил zero-size return в reader/writer без изменения serialized bytes.
Три sanitizer launcher теперь запрещают recovery через
`-fno-sanitize-recover=all`. Первоначальный failed run и успешные повторы
разделены в отчёте; старые exit-code-only результаты больше не описываются как
доказательство отсутствия UBSan diagnostics.

## Дополнение после PR #1

Merge `8136e3b` и последующий `1678e7d` сохранены. Дополнительная независимая
проверка доведена до точного upstream `d24f31a` и описана в
[отчёте PR #1](native-first-pr1-integration-2026-11-16.json).

- DDS metadata admission: **11 passed** в обычном и строгом ASan/UBSan
  запуске; **10 351 C++ checks**, включая 1 784 allocation checks и 23 отказа
  с успешным повтором. Production DDS inputs в `d24f31a` совпадают с проверенным
  `8136e3b`; позже изменён только поясняющий комментарий теста. Параллельный
  отчёт сохранил 10 214 checks: sweep перебирает фактически наблюдаемые выделения,
  эти числа не являются фиксированным требованием.
- Portable native resource/audio pipeline на точном upstream fixture:
  **9 passed, 1 historical-cache skip**, без failures/errors. Созданы 178 real
  AOT `.cpp`; перед повтором сверены 76 source inputs, translator и ELF.
  Выполняются реальные transforms, build driver и export checks; Windows
  compilation/linking и PE payload остаются моделируемой границей fixture.
- Первый запуск выявил **два отказа экспорта** из-за отсутствующих System-файлов
  в fixture. Принят upstream fix `1678e7d`: общий SLICE+SYSTEM inventory,
  настоящие runtime mirrors и проверка реального CMake. Exporter не ослаблялся.
  Первоначальный failed run и успешные повторы сохранены раздельно.
- Архив SOURCE на `87a30e3` не переименован в архив этой более поздней версии.
  Его проверка предшествует PR #1; для поздних изменений выполнены перечисленные
  CPU и build/export fixture проверки.

Полная сборка runtime, запуск игры и визуальное/аудио сравнение не выполнены:
недоступны требуемый Clang/VU и Windows/graphics toolchain, а также полный
соответствующий RPK/ISO/`disc.at1pak`. Существующий Clang gate сохранён.
Для игровых сцен нет новых измерений FPS, median/p95/p99 frame time, CPU/GPU load или RSS.
Компонентный process RSS при отказе DDS admission описан отдельно и не является
измерением памяти игры.
JP/RU, HD, диалоги, бой, FMV, звук, saves и live settings требуют отдельной retail
приёмки; успешные CPU fixtures не подменяют её.

## Следующие законченные срезы

1. Настоящий пункт и дочерняя страница «Настройки ПК»: проверенный System owner,
   selector/widgets, confirm/return/cleanup, оригинальная отрисовка текста и команды
   в существующий host backend. Проверить JP/RU, apply/cancel/reopen и потерю фокуса.
2. Проследить подтверждённый 2D/UI ресурс от RPK/FP/TIM2 до upload/CLUT/draw.
   Только после этого переносить конкретного потребителя на прямой native draw,
   сохраняя GS как эталон и fallback для неподтверждённых операций.
3. На одинаковых сценах и данных измерить частоту simulation/presentation,
   median/p95/p99, CPU/GPU и память; затем выбирать следующий bottleneck.
   Замена audio/video требует восстановленных событий и требований к синхронизации.
