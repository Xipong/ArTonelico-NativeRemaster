# Память и строки: границы EE и IOP

Сначала определите исполнителя. `native/at1_native_memory.cpp` и [`at1_native_strings.cpp`](../../native/at1_native_strings.cpp) обслуживают **проверенные циклы JP EE AOT**. [IOP `libs.cpp`](../../upstream/runtime/runtime/src/iop/libs.cpp) напротив вызывает [`native_memory.hpp`](../../upstream/runtime/runtime/src/iop/native_memory.hpp) из зарегистрированных сервисов `sysclib`. Перенос алгоритма на host не меняет вызывающую конвенцию, очереди/устройства, бюджет инструкций или формат state.

## EE: сохранять исходную границу возврата

Каждая публикация EE RAM уведомляет `scene_registry_revision::written`: обычные
`st8/16/32/64/128` и нативные `copy_to_ram`, `fill_ram`, `store_ram` из
[`memory.hpp`](../../upstream/runtime/runtime/include/ps2/memory.hpp) обслуживают
одних потребителей `WorldResources`. Нативный writer передаёт уже допущенный
физический диапазон; clipping, wrapping и watches остаются у исходного сервиса.
Для wrapping сервис публикует отдельные физические части. Ошибка staging и
пустая запись не делают ресурс dirty; успешная публикация происходит до
callback, RPC ACK или wakeup. Настройки диагностического bulk epoch и registry
не управляют производственным наблюдателем сцены.

[`ram_address.hpp`](../../upstream/runtime/runtime/include/ps2/ram_address.hpp)
задаёт общую нормализацию адресов для памяти и наблюдателей: uncached
`0x20000000/0x30000000`, kernel aliases и 32 MiB mirrors обозначают тот же
физический диапазон. MMIO, ROM и scratchpad не становятся EE RAM после
применения маски. Публикация не меняет allocation lifetime; повторное чтение
одинаковых байтов сохраняет прежнюю immutable lease.
`tests/runtime/test_bulk_write_sources.py` проверяет реальные CDVDFSV/SIF/FILEIO
publishers и `st8` через RAM mirrors на mesh/material/object consumers;
`tests/runtime/test_iop_read_publication.py` проверяет новый mesh и material
в момент исходного ACK от настоящего CDVDFSV job, включая отказ staging.

`memset` (`0x3d5b7c`) и `strlen` (`0x3d7064`) целиком исполняются нативными владельцами. Инструментация удаляет оба прежних тела из generated AOT. На месте остаются четыре исходных входа каждой функции: они передают обычный вызов или сохранённое продолжение одному владельцу. Пролог, терминальная итерация, хвост, возврат и исходное списание бюджета больше не требуют второй реализации.

Быстрые пакеты до 256 блоков остаются внутренней оптимизацией. Для `memset` это выровненная canonical RAM с одинаковым байтом во всех 128 битах; `strlen` использует `memchr` только на подтверждённых незавершающих чанках. Watchpoints, scratchpad, MMIO, aliases, нестандартные регистры или недостаточный бюджет исполняются через общий нативный путь и обычные `ld8/ld64/ld128` либо `st8/st64/st128`. Сохраняются все register lanes, порядок памяти и исходные backedge-паузы. У `memset::WordStored` предыдущая 8-байтовая запись уже выполнена: после загрузки состояния она не повторяется. Скрытого host-состояния и новых полей save state нет.

`tests/runtime/test_native_memory.py` и `tests/runtime/test_native_strings.py` сравнивают исходный и преобразованный leaf на каждом yield/return, RAM, scratchpad и CPU. Проверяются порядок watch/MMIO-вызовов, отказ от паузы с пополнением бюджета и прямой вход в сохранённые продолжения. Входы `AT1_GENERATED`, `AT1_ELF`, необязательный `AGENT_OUT_DIR`; для строгой проверки `AT1_MEMORY_SANITIZE=1` или `AT1_STRINGS_SANITIZE=1` соответственно. Контроль — собранный mutant с неверным бюджетом обязан провалиться. Полный ELF/AOT hash, исходные callers и номера direct entries остаются обязательными; при смене инструментирования generated-стадия пересобирается.

## IOP: сохранять границы и alias вызывающего модуля

| Сервис | Условие, которое нельзя упростить |
|---|---|
| `memchr`, `memcmp` | Весь byte-request в физическом окне 8 MiB; разбить по зеркалам 2 MiB и проверить конец в расширенной арифметике. Иначе оригинальные `read8` с прежним ранним выходом. `memcmp` возвращает точную разность unsigned bytes, не только знак. |
| `strcmp`, `strncmp`, `strlen` | Маскированные RAM aliases; предел 4096 для сравнения (`min(n,4096)` для `strncmp`), результат −1/0/+1. Для `strlen` предел 65536. |
| `strcpy`, `strcat` | Независимые пределы по 4096; source snapshot до записи, NUL даже на пределе, `strcat` сначала ищет конец. Contiguous overlap — `memmove`, при wrapping сохранить копию исходной строки; вернуть исходный destination alias. |
| `strncpy` | Максимум 2 MiB вывода, нулевое дополнение; не добавлять NUL сверх заполненного лимита. Только unwatched contiguous dest в 8 MiB окне идёт прямо; иначе упорядоченные `write8`. |
| `strchr` | Исходный неограниченный поиск **включает** NUL; в RAM читать до 256 байт за шаг без пересечения зеркала/окна, вне её — исходные `read8`. |
| `index`, `strrchr`, `strstr` | Первые два ищут в 4096-байтовом префиксе **без** терминатора, выбирают первый/последний адрес. `strstr` ограничивает обе строки независимо, пустой needle возвращает исходный haystack; не продолжать совпадение за границу. Вернуть исходный virtual alias, включая wrap uint32. |

`AT1_SYSCLIB_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python -m pytest -q tests/runtime/test_native_sysclib.py` вызывает реальные зарегистрированные handlers: независимый byte-loop сравнивает результат, неизменённые регистры и все байты памяти, включая MMIO, watches, aliases и перекрытие. Это не проверка темпа игры.

## Журнал диагностики — не источник игрового состояния

[`BoundedJsonlSink`](../../native/at1_bounded_jsonl_sink.hpp) получает путь, интервал, label, limit и lazy producers; нативный source-адаптер выбирает source frame, формат и лимит 4096. Файл создаётся эксклюзивно (`wbx`), интервал включительный, header — при первой записи; не вычислять строку при отказе/вне интервала. Explicit session end обязателен из-за `_Exit`, деструктор лишь резерв. `tests/test_native_art_trace.py` исполняет production trace writer, проверяет source geometry, asset identity, footer, лимит записей и отсутствие файла при disabled/несуществующем интервале. Журнал не доказывает видимость или принадлежность пикселей.
