# Файлы и состояние IOP: когда можно публиковать байты

[IOP `io.cpp`](../../upstream/runtime/runtime/src/iop/io.cpp) владеет fd, позицией и EOF; [`disc.cpp`](../../upstream/runtime/runtime/src/disc.cpp) выбирает native container или прежний секторный источник. Логические байты, запрошенные у backing reader, — не физический диск и не время загрузки сцены. Не вводите второй cache/индекс и не применяйте правила native pack к raw ISO или callback-диску.

| Путь | Что разрешено менять | Что остаётся у потребителя |
|---|---|---|
| `ioman`, `cdvdman` async/stream, `cdvdfsv` → IOP | Из проверенных spans непосредственно в обычную RAM (до 2 MiB) | fd/stream position, job, delay, callback и wakeup. Для watches, MMIO, scratchpad/выхода за физическое окно — исходная упорядоченная запись. |
| `cdvdfsv` → EE; FILEIO sync и async layouts | Ограничить запись остатком 32 MiB RAM; проверить всю разрешённую исходную передачу до первого байта. Для FILEIO зафиксировать destination **до** записи, даже если он перекрывает request. | Один watch, исходная классификация пакетов, ACK и порядок reply/completion; ранний ACK асинхронного FILEIO не означает прочитанный файл. |
| `sceSifLoadIopHeap` method 3, [`iop/sif.cpp`](../../upstream/runtime/runtime/src/iop/sif.cpp) | Путь из EE читается до 4096 байт с wrapping. Публиковать каждый успешный chunk 64 KiB через `iop::put_ram`, сохраняя зеркала. | Ошибка закрывает fd, не публикует failed chunk, но **не откатывает** более ранние chunks. |
| `disc::read_file(path,limit,out)` → CDVD module / LOADFILE | Не выделять для directory/размера >64 MiB; empty — без I/O. Native extent и CRC проверяются до публикации. | На raw disc сохранить округление/zero padding: CDVD ранее принимал нули, LOADFILE отбрасывает полный отказ (`KE_FILEERR`, −203), частичный неподходящий ELF — `KE_ILLEGAL_OBJECT`, −201. |

**Полный request ≠ любая транзакция.** `AT1PAK01` (`Pak::read_spans`) проверяет и закрепляет все ненулевые 64 KiB блоки до первого callback. Четыре FIFO-слота, pinned slot при вытеснении заменяется, а не перезаписывается. До четырёх блоков план на стеке; подготовка под lock, callbacks без lock. Reopen из callback не инвалидирует snapshot. CRC, обрезанный backing и ошибка выделения при подготовке не продвигают fd/stream, не выдают payload/сигнал завершения. Callback, бросивший исключение *после* начала публикации, не получает rollback. `disc::read_exact_bytes` может изменить промежуточную staging-память при ошибке, но не fd. Границы проверять вычитанием, без переполнения offset+size. Пустой запрос валидного fd не читает и не двигает его; неизвестный fd остаётся ошибкой. `io::read_to_iop` на ROM/raw выделяет не размер гостевого запроса, а доступный остаток, даже при `UINT32_MAX`.

**Сохранение `iopio`.** При загрузке собрать временную таблицу: максимум 61 дескриптор 3..63, без дублей; проверить позиции, backing, флаги и размер memory-backed до allocation (64 KiB; ROMVER — 15 байт с `\n`). Только затем swap: неверная секция не меняет открытые fd. `state::Reader/Writer::bytes` с нулевой длиной возвращает сразу; порядок и ширина полей, выбор native/raw и формат обычной карты не меняются. Это атомарность секции, не всей машины; метаданные не сверяются с другим смонтированным диском.

**Контроль без retail-данных** (из корня):

```sh
AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  UBSAN_OPTIONS=halt_on_error=1 python -m pytest -q \
  tests/test_native_file_io.py tests/test_native_pak_spans.py \
  tests/test_native_disc_transfer.py tests/test_native_fileio_spans.py \
  tests/test_iop_file_state.py tests/test_iop_read_bound.py
```

Сравнивать полный guest RAM/соседние байты, position, уведомление и ответы при CRC/truncation/allocation failure, пустом/просроченном fd, alias и перекрытии. Для raw и native одинаковые несекторные synthetic файлы, границы 2 MiB/64 KiB, старое fd ABI и обрыв каждой позиции state section. Профили выделений и скорости копирования: [native-file-io.md в `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-file-io.md), не оценка текущего PLAYER.
