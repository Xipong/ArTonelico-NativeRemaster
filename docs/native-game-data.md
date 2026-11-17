# Нативные игровые данные AT1PAK01

> Исторический формат и замеры прежнего PLAYER. Текущая нативная сборка запускается только из [каталога компонентов AT1LAY01](component-data-format.md). AT1PAK01 используется как вход для одноразового импорта, не как источник при запуске.

## Продуктовый контракт

Самодостаточная директория `game-data/` содержит **ровно три файла**:

- `boot.elf` — неизменённый retail ELF, извлечённый из фактического `SYSTEM.CNF / BOOT2`;
- `disc.at1pak` — индексированный транспорт полного логического CDVD-пространства;
- `manifest.json` — переносимый JSON: геометрия, BOOT2, размеры и SHA-256 двух payload-файлов. Собственный хеш manifest вычисляет валидатор, а не сам manifest.

Launcher принимает `--game-data DIR` / автоматически находит `game-data` около PLAYER и передаёт native runtime:

```text
ps2run boot.elf --disc disc.at1pak [остальные штатные параметры]
```

Публичный launcher принадлежит отдельному integration lane. Нативный host уже поддерживает это сочетание: открывает контейнер до окна, читает `SYSTEM.CNF` и сохраняет **guest** argv[0] `cdrom0:\SLPS_256.04;1`, хотя файл на PC называется `boot.elf`. Если `--disc` отсутствует, host может найти `disc.at1pak` в каталоге ELF. Явно заданный отсутствующий/повреждённый disc приводит к ошибке, не к незаметному ELF-only старту. Старый raw ISO route остаётся доступным.

Данные не извлекаются при запуске; внешний ISO, исходный C: путь, SDK, модели, декомпиляция или live compiler для этого контейнера не нужны. Наличие контейнера само по себе не меняет настройки существующих EE/VU live facilities; public launcher управляет ими по прежнему контракту.

## Формат v1 (little endian)

128-байтовый header, затем `count` записей индекса по 16 байт, затем плотно записанные ненулевые блоки **без сжатия**:

| Offset | Тип | Значение |
|---|---|---|
| 0 | char[8] | `AT1PAK01` |
| 8 | u32 | version = 1 |
| 12 | u32 | header bytes = 128 |
| 16 | u32 | logical sector bytes = 2048 |
| 20 | u32 | block bytes = 65536 |
| 24 | u64 | полный logical size |
| 32 | u64 | ceil(logical / 65536) |
| 40 | u64 | index offset = 128 |
| 48 | u64 | data offset = 128 + count × 16 |
| 56 | byte[32] | SHA-256 исходного логического потока, информационный provenance |
| 88 | byte[40] | нули, зарезервировано |

Запись индекса: `u64 physical_offset, u32 stored_bytes, u32 CRC32/IEEE`.

- Полностью нулевой логический блок: **только** `(0,0,0)`, физические данные отсутствуют.
- Ненулевой блок: полный raw block, последний может быть короче; размер обязан точно совпадать с его логической длиной. CRC вычисляется по всем его байтам.
- Ненулевые extents должны идти подряд и по порядку, без перекрытий, пробелов, альтернативных codec/flags или хвостовых неиндексированных данных.
- Предел логического размера reader: 16 GiB, размер кратен 2048. Известный продуктовый импорт/валидатор дополнительно требует точную retail-идентичность.
- Старый/неизвестный magic/version, ненулевые reserved, неверные размеры/count/offset, обрезание индекса/данных и лишний хвост отвергаются. `.at1pak` и любой `AT1PAK`-family header не откатываются к raw ISO при ошибке.

Это не переименование ISO: физические смещения отличаются от LBA, нулевые блоки опущены, присутствуют собственный строгий индекс и проверяемые блоки. При этом сохраняются **все** исходные логические байты, включая ISO9660, каталоги, padding и произвольные обращения игры по LBA. Не требуется предполагать, что игра читает только известные ресурсы/файлы.

## Native API / wiring

Канонические модули:

```text
native/at1_game_data_pak.hpp
native/at1_game_data_pak.cpp
```

В runtime они staging-копируются в `runtime/include/at1_game_data_pak.hpp` и `runtime/src/at1_game_data_pak.cpp`. **Единственная новая compilation unit для CMake — `runtime/src/at1_game_data_pak.cpp`.** Новый `host/game_data_boot.hpp` — header-only consumer. Изменены существующие `runtime/src/disc.cpp`, `runtime/include/ps2/disc.hpp` и `host/main.cpp`; `system.cpp` не менялся в этой lane.

`ps2::at1::data::Pak::open(path, why)` проверяет header/индекс/физический размер. `read(offset, out, size)` либо выдаёт ровно все запрошенные байты, либо бросает исключение (включая EOF overrun, short read после открытия, CRC mismatch). Только индексированные zero blocks синтезируют нули. CRC проверяется при первом чтении блока, не через полный scan на старте.

Reader удерживает индекс и **четыре raw-блока по 64 KiB** (FIFO cache), синхронизирует seek/cache mutex'ом. Временный raw index во время `open` имеет такой же ограниченный размер, как индекс. Никаких whole-disc mmap/decode/cache и неконтролируемых фоновых потоков.

`disc::open(path)` выбирает native reader и передаёт его полный logical size уже существующему ISO9660/LBA consumer. CDVD, потоковое чтение, `find`, layer-search и BOOT2 используют один `disc::Reader`; исключения native read не превращаются в старую raw-ISO zero-padding ветку. `read_boot_elf` сохраняет свой bool/error контракт и возвращает отказ при исключении native reader. `disc::read_boot_program` позволяет host получить guest имя без второго 10-MB boot buffer.

`host/game_data_boot.hpp::prepare_direct_disc` реально вызывается из `host/main.cpp`, а не только из теста. Actual `boot.elf` читается host'ом в bounded buffer, этот **же** buffer передаётся в прежние `load_elf`, `supports_elf` и fastboot bind. Passive confirm-to-Start/Enter binding сохранён.

**Граница доверия:** SHA, записанный в header/manifest, не подпись и не доказательство происхождения. Producer проверяет полный исходный SHA и полный восстановленный поток; runtime продолжает проверять вычисленный SHA **фактически загруженного ELF**, а не serial/header assertion. Prototype/wrong ELF не становится разрешённым из-за корректной структуры контейнера. CRC обнаруживает повреждение блока, не удостоверяет его автора.

### Буфер чтения и русский source bind

Исторический результат V16d ниже относится к filebuf repair. В текущей
native-first итерации дополнительно ускорен CRC32/IEEE без изменения полного
source authentication: [изменение, компонентные замеры и границы](native-pak-startup.md).

Перед `file_.open` reader задаёт `file_.rdbuf()->pubsetbuf(nullptr, block_bytes)`.
На поставляемом Windows llvm-mingw/libc++ это один внутренний owned-буфер
**64 KiB** вместо default refills по 4 KiB. Exact seeks, CRC каждого нового
блока, FIFO cache и все отказы сохранены. Это не persistent trust-cache:
русский overlay по-прежнему читает и вычисляет полный SHA-256 реального RPK.
Для другого STL величина ускорения не обещается: `pubsetbuf` implementation-specific.

На реальном `disc.at1pak` через Windows UNC к WSL полный логический RPK
**1,366,632,448 байт** прочитан и проверен за **63.0104 → 11.5549 s**.
Внутри physical-read boundary: 59.8679 → 8.3624 s; CRC около 2.46 s,
работа вне reader (CNG и цикл) около 0.63 s. Во всех вариантах реально
вычислен тот же SHA `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784`.
Это компонентный замер полного source bind, **не полное время запуска игры**
и не cold-disk benchmark. Независимый production `configure()` принял 1404
targets за 12.4413 s; read failure, последний изменённый байт returned span,
ELF drift и повторный configure отвергнуты. Исходные данные открыты readonly.

Точный принятый `.cpp` SHA:
`66471b9242bdd7b16dca86d6bc16653025b80b37c4a7f661914d4de76c8ec74f`.
На этом кандидате прошли 37 Linux и 37 native Windows reader cases.
Измерения, проверочные программы и исходные отказы:
`logs/agent-runs/at1-source-handoff-7e399bd46a364ef4b08516140f79f920/kept/out/`
относительно workspace. Публичная игровая приёмка следующего PLAYER ведётся
отдельно в [MODLOG](../MODLOG.md).

## Producer / exporter seam

`tools/build_game_data.py` использует только stdlib. Build запускается под `agent-storage`, создаёт один pack в owned output, проверяет исходный SHA, полностью декодирует/хеширует результат, сверяет BOOT2 и `boot.elf`, затем atomically публикует новый каталог через Linux `renameat2(RENAME_NOREPLACE)`. Существующий destination не перезаписывается. Перед импортом проверяется запас: worst-case pack + 10 GiB. Исходный ISO открыт только `rb`, исходные размер/mtime/inode проверяются повторно. Полной распаковки, копии HD pack или второй полной ISO-копии нет.

Пример (новый destination и новый receipt):

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-game-data-import -- \
  /home/xipong/agent-work-main/scripts/agent-python tools/build_game_data.py \
  --source '/path/to/read-only-retail.iso' \
  --destination '/new/private/game-data/revision' \
  --receipt '/new/private/game-data/revision.import.json'
```

Exporter вызывает **producer-owned** функцию:

```python
validate_game_data_dir(root: Path) -> dict
# {'schema': 1, 'logical_bytes': int,
#  'files': [{'path': 'boot.elf' | 'disc.at1pak' | 'manifest.json',
#             'size': int, 'sha256': str}, ...]}
```

Она строго проверяет ровно три regular file без symlink ancestors, schema/identity/layout, actual ELF SHA, manifest inventory, CRC всех блоков, полный logical SHA и packed BOOT2 == external ELF. Возвращает реальные размеры/хеши, включая отдельно вычисленный SHA manifest. Это **полная offline/export проверка** (читает pack целиком), не startup code. Публичный переносимый manifest не содержит локальных путей. Private import/verification receipts лежат рядом с каталогом, не внутри него.

## Реальный импорт v16

Private payload: `builds/ArTonelicoNative/private/game-data/retail-2f0a3fe2-v16/` относительно workspace.

| Файл | Байты | SHA-256 |
|---|---:|---|
| boot.elf | 9,974,324 | `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15` |
| disc.at1pak | 3,762,854,000 | `d9096c0283ef01be72d2d8a6e4c35c51130ec8ed5ba93f8dfa7c33eeeb9093b5` |
| manifest.json | 599 | `cb96855e7aa70b4f0bfc1bc8940f3fc86113bba051063da75ecbfb012539326d` |

Логический disc — 3,783,163,904 байта / 1,847,248 секторов; SHA `e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e`. Блоков 57,727, zero blocks 324. Индекс 923,632 байта. Итоговые три файла занимают 3,772,828,923 байта; allocated bytes могут отличаться из-за filesystem allocation.

Экономия pack против raw logical ISO — **20,309,904 байта, около 0.537%**: эта игра почти не содержит полностью нулевых 64-KiB блоков. Это небольшой выигрыш размера, не заявление о сильном сжатии. Один EXE / self-extract не улучшил бы EE CPU performance и потребовал бы распаковку либо дополнительный complexity; выбран data-dir route.

Чистый `Pak::open` читает ровно header + index = **923,760 байт**, два physical read; затем ISO9660 consumer читает только каталог/metadata по запросу, а boot — отдельно 9,974,324 байта. Постоянный индекс + raw cache — около 1,185,776 байт; отдельно filebuf до 64 KiB и небольшой служебный overhead. Существующий `boot()` может повторно открыть disc для external-ELF старта; это ещё bounded metadata pass, не полный scan/extract. Время metadata-only `open` не равно времени русского source bind; его компонентный замер приведён выше. Холодный запуск целиком дополнительно зависит от диска/OS cache и создания renderer.

## Проверки

- `tests/test_game_data.py`: production C++ reader + production `disc.cpp` + настоящий host helper; sparse/unaligned/cross-block/EOF, metadata-only open/cache, CRC, truncation до/после open, version/unknown header, corrupt index/extent/count, manifest/hash/prototype/portable-layout failures, atomically published fixture, actual ELF binding сохранён в host. Без игры/окна/карты.
- `tests/test_game_data_real.py`: собирает тот же harness существующими g++ и Windows llvm-mingw; Linux full native byte-for-byte roundtrip против исходного ISO, deterministic random reads и sampled chunk seams; actual native ISO9660/BOOT2/CDVD и explicit/default bootstrap на Linux/Windows. Сохраняет компактный source-bound receipt, компиляторы/EXE удаляются storage wrapper.
- Проверено: **37 pytest cases passed** (`agent-storage`, g++ `-Wall -Wextra -Werror`), без игры/окна/карты.
- Реальный Linux C++ roundtrip сравнил все **3,783,163,904 байта** с исходным ISO, плюс **2,048** deterministic random reads и **1,031** sampled chunk-seam reads; EOF overrun отвергнут. Время этой проверки — 25.4079 s (не startup benchmark).
- Реальные Linux **и Windows PE** reader/ISO9660/BOOT2/CDVD/explicit-default bootstrap проверки прошли; ISO9660 consumer индексирует 132 записи. Чистый `open` на обеих платформах подтвердил 2 reads / 923,760 bytes. Windows harness собран существующим llvm-mingw статически, без новых SDK/DLL.
- `host/main.cpp` отдельно прошёл `-fsyntax-only` существующим Windows llvm-mingw. Для whole-host unit нужен Clang: g++ не понимает уже существующие VU intrinsics `__builtin_elementwise_min/max` / `__builtin_reduce_or`; g++ годится для изолированного reader/disc harness, но его whole-host отказ не является дефектом data route.
- Private receipts: `retail-2f0a3fe2-v16.import.json` и `retail-2f0a3fe2-v16.native-verification.json` рядом с payload; последний имеет `status: passed`, `sources_stable: true`.

Полная PLAYER сборка, CMake/exporter wiring, игровой прогон и campaign acceptance принадлежат parent integration lane. Эти no-game тесты не доказывают полную проходимость, производительность EE/VU или GPU gameplay.
