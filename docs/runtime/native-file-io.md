# Файлы и состояние IOP: когда можно публиковать байты

[IOP `io.cpp`](../../upstream/runtime/runtime/src/iop/io.cpp) владеет fd, позицией и EOF; [`disc.cpp`](../../upstream/runtime/runtime/src/disc.cpp) читает только установленный `AT1LAY01` и его открытые файлы. ISO/PAK, callback mount, ISO9660 walk и поиск второго слоя удалены из PLAYER; они не служат запасным путём при ошибке каталога. Секторный ABI оставлен для ещё живых вызовов игры и выбирает те же установленные байты. Учёт логических байтов — не измерение физического диска или времени загрузки сцены.

| Путь | Что разрешено менять | Что остаётся у потребителя |
|---|---|---|
| `ioman`, `cdvdman` async/stream, `cdvdfsv` → IOP | Из проверенных spans непосредственно в обычную RAM (до 2 MiB) | fd/stream position, job, delay, callback и wakeup. Для watches, MMIO, scratchpad/выхода за физическое окно — исходная упорядоченная запись. |
| `cdvdfsv` → EE; FILEIO sync и async layouts | Ограничить запись остатком 32 MiB RAM; проверить всю разрешённую исходную передачу до первого байта. Для FILEIO зафиксировать destination **до** записи, даже если он перекрывает request. | Один watch, исходная классификация пакетов, ACK и порядок reply/completion; ранний ACK асинхронного FILEIO не означает прочитанный файл. |
| `sceSifLoadIopHeap` method 3, [`iop/sif.cpp`](../../upstream/runtime/runtime/src/iop/sif.cpp) | Путь из EE читается до 4096 байт с wrapping. Публиковать каждый успешный chunk 64 KiB через `iop::put_ram`, сохраняя зеркала. | Ошибка закрывает fd, не публикует failed chunk, но **не откатывает** более ранние chunks. |
| `disc::read_file(path,limit,out)` → CDVD module / LOADFILE | Проверить имя, тип и лимит потребителя до выделения; читать ровно размер файла. | Ошибка чтения оставляет `out` пустым и не подменяется нулями. LOADFILE сохраняет различие отсутствующего файла (`KE_FILEERR`, −203) и неподходящего ELF (`KE_ILLEGAL_OBJECT`, −201). |

**Полный request ≠ любая транзакция.** `disc::read_native_bytes` и `read_native_file` готовят весь запрос до вызова sink. Обрезанный файл и ошибка выделения при подготовке не продвигают fd/stream и не выдают payload или сигнал завершения. Закрытие mount из sink не инвалидирует уже подготовленные байты. Callback, бросивший исключение после начала публикации, не получает rollback. `disc::read_exact_bytes` может изменить промежуточную staging-память при ошибке, но не fd. Границы проверяются вычитанием, без переполнения offset+size. Пустой запрос валидного fd не читает и не двигает его; неизвестный fd остаётся ошибкой. `io::read_to_iop` выделяет не размер гостевого запроса, а доступный остаток, в том числе для ROMVER и `UINT32_MAX`.

**Сохранение `iopio`.** При загрузке собрать временную таблицу: максимум 61 дескриптор 3..63, без дублей; проверить позиции, backing, флаги и размер memory-backed до allocation (64 KiB; ROMVER — 15 байт с `\n`). Только затем swap: неверная секция не меняет открытые fd. `state::Reader/Writer::bytes` с нулевой длиной возвращает сразу; порядок и ширина полей и формат обычной карты не меняются. Raw/ISO пути в PLAYER нет: сохранённый fd повторно привязывается к точным sector + size установленного файла. Это атомарность секции, не всей машины; каталог без совпадающих sector + size отказывается восстанавливать fd. Старый формат не хранит хеш содержимого файла.

**Чтение и публикация — разные владельцы.** [`native/at1_game_data_layout.cpp`](../../native/at1_game_data_layout.cpp) читает Windows-компоненты с явным смещением, не с общей позицией дескриптора. `disc.cpp` наращивает переиспользуемый staging до проверенного размера. Существующий ограниченный worker готовит байты CDVD заранее, но [`cdvd.cpp`](../../upstream/runtime/runtime/src/iop/cdvd.cpp) и [`cdvdfsv.cpp`](../../upstream/runtime/runtime/src/iop/cdvdfsv.cpp) сохраняют исходный момент публикации. Байты, callback, RPC и wakeup не появляются при short read; более ранним публикациям не нужно ждать другой незавершённый запрос. [Проверка порядка и восстановления](../../tests/runtime/test_iop_read_publication.py).

**Контроль без retail-данных** (из корня):

```sh
AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  UBSAN_OPTIONS=halt_on_error=1 python -m pytest -q \
  tests/test_native_file_io.py tests/test_component_disc_reader.py \
  tests/resources/test_native_disc_transfer.py tests/resources/test_native_fileio_spans.py \
  tests/runtime/test_iop_file_io.py
```

Сравнивать полный guest RAM/соседние байты, position, уведомление и ответы при truncation/allocation failure, пустом/просроченном fd, alias и перекрытии. Используются настоящие именованные Layout с синтетическими файлами: границы 2 MiB/64 KiB, старое fd ABI, обрыв каждой позиции state section и повтор чтения из того же открытого файла после устранения truncation.

## Загрузка данных в диагностическом host

Обычный `ArTonelico.exe` использует [встроенную проверку запуска](../player/README.md).
Собранный для разработки host без embedded entrypoint принимает отдельные
пути ELF и layout:

```sh
/absolute/diagnostic/ps2run /absolute/game-data/boot.elf \
  --disc /absolute/game-data/disc.at1layout --window
```

Без `--disc` выбирается `disc.at1layout` рядом с ELF. `--game-dir` задаёт
существующий каталог записей и пользовательского состояния независимо от
положения игровых данных. `--quick-dir` и явный путь карты сохраняют свой
приоритет. Работайте с изолированной картой и не меняйте импортированные
компоненты во время прогона.

Host аутентифицирует те же загруженные байты ELF, которые затем исполняет.
`BOOT2` из установленного `system/SYSTEM.CNF` задаёт гостевое имя `cdrom0:`,
а не имя файла host. Layout обслуживает загрузку и обычные file lookups;
оставшиеся LBA-вызовы читают те же установленные байты.

Цель `ps2discinputtest` в `upstream/runtime/CMakeLists.txt` проверяет
синтетические корректные и повреждённые IRX/ELF. Сценарий
[disc_boot.py](../../upstream/runtime/tests/disc_boot.py) запускает настоящий
host с синтетическим layout: допустимые данные достигают проверки retail
identity, неподдержанные входы отклоняются раньше. Неизвестный синтетический
ELF намеренно отвергается; это не подтверждает игровой запуск.
