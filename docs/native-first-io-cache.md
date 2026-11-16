# Native-first: продолжение от `17adcf2`

Это законченные локальные улучшения действующих consumers поверх существующего
AOT-порта. Основные изменения — bounded whole-file I/O для модулей и LOADFILE,
проверка HD-кэша до чтения payload, сохранение кэша при отказах памяти и проверка
настоящего AOT fallback штатного меню. Пункт «Настройки ПК», новый 3D renderer
и замена SPU2/FMV в этой итерации не реализованы.

## Изменения и потребители

| Изменение | Основные файлы | Реальный consumer |
| --- | --- | --- |
| Bounded whole-file reader, точный размер native-запроса, публикация только после успеха | `upstream/runtime/runtime/include/ps2/disc.hpp`, `upstream/runtime/runtime/src/disc.cpp` | `kernel::read_disc_file` в `iop/cdvd.cpp`, `load_ee_elf` в `iop/sif.cpp` |
| Проверка бюджета и pinned owners до DDS payload | `native/at1_hd_textures.cpp/.hpp` и их runtime-копии | `Consumer::lookup` → `plan_hd` → существующий GPU arena/BC painter |
| Атомарность служебных выделений кэша | Те же `.cpp`; `tests/native_texture_overrides_test.cpp` | Тот же HD consumer, включая локализованные замены |
| Настоящий yield/resume при отказе native System preparation | `tests/native_system_menu_test.cpp`, `tests/test_native_system_menu.py` | Штатный System draw, неизменённая AOT-функция и её continuation |
| Сохранение лицензий зависимостей в SOURCE | `tools/package_port.py`, `tests/test_package_port.py` | Настоящий SOURCE ZIP export и readback |
| Portable resource/audio build/export pipeline | `tests/test_native_slice_pipeline.py`, `tests/run_portable.py` | Текущие instrumenters, build driver и SOURCE/PLAYER exporters |
| Повторяемое измерение cache admission | `tools/benchmark_hd_cache_admission.py`, `tests/native_hd_cache_admission_bench.cpp` | Реальные версии production `Consumer` на закреплённых коммитах |

Во время работы в `main` параллельно появились native System preparation,
прямое чтение DDS base level и IOPHEAP bulk publication. Эти изменения сохранены
при объединении. Последующие улучшения admission измеряются относительно уже
потокового DDS reader (`4ff8af1`), чтобы не приписывать им прежнее устранение
whole-file staging. Общие контракты описаны в
[состоянии архитектуры](native-first-status.md).

## Что стало нативным

### Файлы модулей и LOADFILE

`disc::read_file(path, limit, out)` использует существующий `AT1PAK01` reader
и его CRC/block cache. Он проверяет размер и extent до выделения, читает
объявленное количество байтов и передаёт готовый buffer только после успеха.
CRC, короткое чтение или недопустимые границы не публикуют неполный native файл
в guest RAM. Общий helper заменяет отдельную подготовку sector buffers у двух
действующих загрузчиков.

Предел 64 MiB у этих consumers сохранён. Legacy disc readers сохраняют округление
до сектора, zero padding и прежние различия ошибок: CDVD helper принимал
zero-filled buffer после `false`, LOADFILE отвергал его. Сохранены проверки ELF,
загрузка выбранной section и коды `KE_FILEERR`/`KE_ILLEGAL_OBJECT`. Нового индекса,
кэша или формата данных нет.

Это host byte I/O внутри существующей границы compatibility. ISO9660/LBA lookup,
гостевые вызовы, RPC, IOP scheduling и игровые сохранения остаются прежними.
Подробности: [native-file-io.md](native-file-io.md).

### HD и локализованные текстуры

Входящий потоковый reader уже исключал временную копию всего DDS. Теперь
валидированный размер base level проверяется против бюджета и удерживаемых
изображений до выделения и чтения payload. Если место удерживают внешние
владельцы, очередной lookup сразу возвращает GS fallback без повторного чтения;
после достаточного освобождения владельцев он повторяет загрузку. `bad_alloc`
при приёме DDS удаляет незавершённую запись, поэтому следующий lookup может
сразу повторить попытку. Оба вида временного отказа не помечают DDS как
повреждённый. Неизвестные ресурсы сохраняют оригинальный GS draw.

Отдельно устранён воспроизведённый дефект `unordered_map`: служебная запись
создавалась после вытеснения и изменения `cachebytes`. `bad_alloc` мог оставить
учтённое, но отсутствующее изображение. Теперь все выделения выбранного cache
admission предшествуют вытеснению, а временная запись удаляется при отказе.
Проверяется успешная повторная загрузка после каждого введённого отказа.

Приоритет локализация → corrections → HD, точные GS/CLUT keys и original fallback
сохранены. `dds_read_bytes` считает байты stream reader, включая частичные
чтения; это не physical disk I/O. Сведение исходного AssetId с GPU draw остаётся
отдельной незаконченной задачей; происхождение DDS не подменяется догадкой об
исходном TIM2. Подробности: [hd-dds-intake.md](hd-dds-intake.md).

### Оригинальное меню System

Объединённая реализация `native/at1_system_menu.cpp/.hpp` вычисляет подсветку,
варианты значений и громкость шести существующих строк без эмулируемого CPU/GS
в чистом расчёте. Малый адаптер допускает только проверенные owner/caller/tables,
воспроизводит итоговый CPU state, записи widgets и списание исходных
205 инструкций. Layout и привязки
генерируются из проверенного ELF; retail addresses в чистом расчёте отсутствуют.

В этой ветке проверка расширена настоящим исполнением отказного пути при
бюджетах 0/32/64: неизменённая AOT-функция останавливается на исходном label,
возобновляется там же и возвращается к оригинальному caller. Сравниваются все
байты CPU и widgets, а не только итоговое выделение выбранной строки.
Проверка выполняет исходное AOT-тело в CPU harness с моделируемыми `preempt`
и dispatch; полный scheduler и последующее выполнение caller не проверяются.

Навигация, update, draw packets и GS сохраняют оригинальных владельцев.
`settings_entry_installed` по-прежнему `false`. Quickmenu не считается
интеграцией «Настроек ПК». Существующие caps 60/120/165/200/240 относятся к host
presentation; они не ускоряют исходную симуляцию и не создают интерполированные
игровые кадры. Подробности: [native-system-menu.md](native-system-menu.md).

## Устранённые привязки и технический долг

- Два whole-file consumers используют один проверяемый reader вместо отдельной
  sector staging логики. Необходимые legacy contracts и allocation bounds сохранены.
- Решение о чтении DDS принимается по валидированным данным и текущему владению
  кэшем. Новых texture IDs, таблиц исключений или shader branches не добавлено.
- Portable native-slice tests больше не берут текущий runtime, ADX sources и
  resource blob из частного рабочего каталога. Настоящий исторический cache
  остаётся отдельным требуемым входом своей проверки.
- SOURCE сохраняет `LICENSE`, `LICENCE`, `COPYING`, `NOTICE` с суффиксами вместе
  с vendored headers. Запрещённые binary/private members по-прежнему исключаются.
- Канонические native-файлы и runtime-копии проверяются на побайтное равенство.
  Второго loader API, resource cache или UI overlay не добавлено.

## Измерения

| Компонент и одинаковый запрос | База | Изменение |
| --- | ---: | ---: |
| Отказ HD admission, 4096² BC3: read-syscall bytes | 16 785 407 | 8 191 |
| Тот же отказ, whole-process peak RSS | 34 688–34 696 KiB | 18 304–18 312 KiB |
| Whole-file запрос 356 803 байт | 358 400 байт через legacy sector route | 356 803 байта через native route |

HD comparison использует точные `4ff8af1`/`a88201c`, одинаковые compiler flags,
два режима отказа и три свежих процесса для каждой комбинации. DDS sparse,
без явного payload prewarm или очистки OS cache. RSS включает setup/VRAM shadow;
`rchar` включает file-buffer prefetch. Экономится примерно 16 MiB ненужного base
vector в этом workload. Полные условия, команды, исходные hashes и измерения:
[benchmark](hd-cache-admission-benchmark.md),
[JSON](hd-cache-admission-benchmark.json).

Whole-file числа — логический размер host-запроса, а не количество физических
чтений PAK. Игровые FPS, median/p95/p99, GPU time и память реального PLAYER
в этой итерации не измерены. Component timings System зависят от harness и
нагрузки общего host; подтверждённого ускорения меню из них не следует.

## Проверка

Подробный итог со списком suites, skips, исходными hashes и дополнительной
проверкой объединения хранится в
[native-first-io-cache-validation.json](native-first-io-cache-validation.json).

Общий переносимый прогон до завершающего объединения: **900 passed, 62 skipped,
0 failures/errors**, **590 успешных subtests**. Выполнены 63 выбранных модуля;
11 полностью пропущены по prerequisites. Ещё 21 модуль и один исторический
тест были исключены явно. После включения дополнительного native-slice модуля
текущий runner выбирает 64 модуля и исключает 20.

После объединения проверены восемь затронутых модулей. Первый запуск выявил
две ошибки export fixture: она не включала обязательную System source pair из
актуального CMake. Исправлен состав fixture, сохранились все защитные проверки.
Полный повтор только этого модуля дал 9 passed / 1 historical-cache skip.
Итог по последним результатам восьми модулей — **357 passed, 20 skipped,
0 failures/errors**, **262 subtests**. Это составной итог с сохранённым первым
неуспешным журналом, а не новый единый запуск; он не складывается с 900 как
независимое покрытие. Проверенный код зафиксирован в `1678e7d`.

Компонентные результаты, включая строгий sanitizer gate объединённого кода:

- HD overrides: 11 tests, 10 214 C++ checks; тот же набор под ASan/UBSan.
  Новый allocation sweep: 21 отказ, 21 успешный повтор, ноль частичных вытеснений.
  Он также независимо проверен с `_GLIBCXX_DEBUG`.
- File/module/LOADFILE/IOPHEAP: 18 успешных случаев, 29 713 C++ checks на
  production readers; все 18 прошли строгий ASan/UBSan.
- System: 1 468 949 differential cases, 15 atomic refusals, 5 проверок минимального
  бюджета и 3 yield/resume сценария; normal и ASan/UBSan.
- Portable native slice pipeline: 9 passed, 1 explicit historical-cache skip;
  реальная цепочка 11 transforms, mutation refusals и build/export fixtures.
- SOURCE/package после завершающего объединения: 88 tests, 253 subtests,
  без ошибок и пропусков.

В завершающих sanitizer builds включён `-fno-sanitize-recover=all`;
диагностика не может быть скрыта успешным кодом завершения. LeakSanitizer
отключён в этой среде; ASan/UBSan результаты не включают проверку утечек. GPU-owner tests используют production owners с явно моделируемым WGPU
C API. Windows build-driver fixtures не являются сборкой готового PLAYER.

## Основные небольшие коммиты

| Коммит | Изменение |
| --- | --- |
| `d34bbc5` | Vendored license files в SOURCE |
| `72f1ae8` | Bounded whole-file I/O для модулей и LOADFILE |
| `a88201c` | Проверка HD budget/pins перед payload |
| `964b0d1` | Настоящий AOT fallback yield/resume для System |
| `362e248` | Atomic metadata allocation в HD-кэше |
| `3c0007c`, `eae94ae` | Воспроизводимый A/B и уточнённые условия измерений |
| `361c163` | Portable native resource/audio pipeline |
| `1678e7d` | Полная System source pair в объединённых export fixtures |

Ветка `native-first-io-cache` объединена в `main` коммитом `8136e3b` через PR #1;
последующая проверенная поправка fixture отправлена непосредственно в `main`.
Параллельные изменения source guards, state и строгих sanitizer builds сохранены.

## Ограничения и следующие приоритеты

Полная конфигурация runtime с доступным GCC остановилась на существующей
проверке обязательного Clang: VU helpers используют поддерживаемые им builtins.
Проверка не отключалась. EE translator и изолированные native consumers собраны
и исполнены отдельно. Полного `disc.at1pak`/ISO, Windows PLAYER и полноценного
игрового окружения здесь нет.

Следовательно, JP/RU, HD-картинка, реальные меню/бой/FMV, звук, загрузка игровых
сохранений и применение настроек в игре не прошли новую игровую приёмку.
Успешные компонентные тесты не устанавливают отсутствие визуальных или
временных регрессий. Исходные игровые данные и пользовательские сохранения
не изменялись.

Следующие законченные срезы:

1. Штатная дочерняя PC-страница System: original widgets, selector/update,
   confirm/cancel/cleanup, JP/RU labels и команды существующему settings backend.
2. Подтверждённая трасса одного 2D/UI ресурса от RPK/FP/TIM2 до CLUT/upload/draw;
   затем прямой native consumer с GS reference/fallback.
3. Сборка PLAYER поддерживаемым toolchain и одинаковые игровые captures для
   baseline/candidate: simulation/presentation, median/p95/p99, CPU/GPU, память.
4. Audio/video consumers только после восстановления событий, clock ownership
   и синхронизации; текущие SPU2/IOP/FMVs сохраняют compatibility.
