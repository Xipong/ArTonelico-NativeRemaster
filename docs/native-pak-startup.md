# Ускорение полного native RPK source bind

## Изменение

В `native/at1_game_data_pak.cpp` и его runtime mirror заменён последовательный
байтовый CRC32/IEEE на **slicing-by-8**. Это тот же reflected polynomial
`0xedb88320`, начальное/конечное XOR `0xffffffff` и проверка **всех** байтов
каждого нового ненулевого блока. Таблица занимает 8 KiB вместо 1 KiB;
дополнительных библиотек, CPU ISA requirements, allocation на каждый блок,
потоков, trust-token или persistent cache нет. SSE4.2 CRC32 не используется:
он вычисляет другой polynomial (CRC32C).

Не изменены header/index parser, physical seek/read, 64-KiB filebuf,
четырёхблочный FIFO cache, mutex/lifetime, cache publication только после CRC,
zero-block semantics и ошибки. Core по-прежнему вычисляет полный CNG SHA-256
реального RPK и отдельно сравнивает actual EVD. ELF/package/source bindings и
process-once/cold-boot guards не ослаблены. Bootstrap/UI/name API не изменены.

## Основание: сохранённый runtime, а не wall-time предположение

Прочитаны оба `native.log` из
`logs/agent-runs/at1-public-verified-9a4ff44a558f466d94c76958eabc2203/kept/out/public-player-evidence.zip`
(пути evidence здесь и ниже относительно workspace `/home/xipong/agent-work-main`).

- RU-normal: отдельный `rpk_sha256_ms=13362`, **1 366 632 448 байт**.
- RU-normal: FXC raster mip=0 **27 856 ms**, mip=1 **37 467 ms**;
  JP-HD-route: **27 690 / 36 656 ms**. Эти GPU timers не доказывают
  непересекающуюся критическую цепочку: их нельзя складывать с wall time.
- RU wall 67.9648 s и present-window 19.851377 s; JP wall 134.2301 s и
  present-window 101.036538 s. Разность включает launcher/private-desktop/setup,
  загрузку и другие стадии; это **не чистое время шейдеров**.

Source inspection не подтвердил повторного whole-RPK hash в Core/UI/names:
Core имеет один `source_hash(rpk)`, UI/name читают actual ELF и UI package,
не RPK. Дополнительные source slices в Core — actual EVD для target-level
сравнения, не ещё один полный scan. AT1PAK01 хранит raw/zero blocks, не
декомпрессирует RPK. Объединять эти consumers новым trust-owner/token ради
несуществующего повторного полного scan не требовалось.

## Измерение actual reader, Windows UNC

Изолированный console component, **без запуска игры/окна/GPU**:
`prepare_direct_disc → disc::open → Pak::read → disc_rpk_source → source_hash/CNG`.
Данные открыты readonly:
`builds/ArTonelicoNative/private/game-data/retail-2f0a3fe2-v16/disc.at1pak`;
ELF — `projects/ArTonelico-NativeRemaster/game-data/boot.elf`.
Использован существующий Windows llvm-mingw compiler, `-O3 -static`.

Порядок ABBA, по два полных source scan на реализацию:

| Реализация | Full source bind, s | Physical read, s | CRC, s |
|---|---:|---:|---:|
| До, A1 | 18.049968 | 14.799875 | 2.493118 |
| После, B1 | 14.953558 | 13.586155 | 0.605116 |
| После, B2 | 13.019560 | 11.632196 | 0.613444 |
| До, A2 | 14.525348 | 11.324842 | 2.462557 |

Во всех четырёх scans:

- SHA-256 равен `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784`;
- 20 854 source calls и 20 854 проверенных physical blocks;
- CRC охватывает **1 366 687 744 физических байта**: полные блоки включают
  края RPK extent; сам source hash охватывает ровно 1 366 632 448 RPK bytes.

Медиана CRC **2.477837 → 0.609280 s**, −75.41%, или 4.07×:
устранено **1.868557 s** CRC CPU-cost на этом полном source bind.
Медиана полного компонента **16.287658 → 13.986559 s**, но physical I/O
менялся между samples, поэтому весь этот выигрыш нельзя приписывать CRC.
Последняя соседняя пара B2/A2 даёт 13.019560 против 14.525348 s при немного
более медленном physical read у новой реализации.

Это bounded **компонентный** benchmark процесса cold-bootstrap source loading,
не холодный OS/disk-cache benchmark и не замер запуска готовой игры.
Инструментация seek/read/CRC находилась только в owned scratch-копиях;
в production не добавлен metrics wrapper.

Полный measurement receipt, исходники probe и candidate:
`logs/agent-runs/at1-pak-crc-measure-11e79b99d12b4d0fb307e42b4848381e/kept/out/`.

## Проверка production consumers и отказов

`logs/agent-runs/at1-pak-crc-checks-f96398bee0504cc08ec5d4d36b02153e/kept/out/`:

- **37 Linux/GCC-UBSan + 37 native Windows** существующих reader tests:
  exact roundtrip/random/unaligned reads, zero/tail blocks, malformed
  header/index/extents, CRC corruption, post-open truncation, EOF, cache,
  production ISO9660/CDVD/BOOT2/auto-parent и отказ raw-ISO fallback.
- Новые `tests/pak_crc_test.cpp` / `tests/test_pak_crc.py`: **2 passing
  platform cases**, в каждом 2772 сравнения с независимым bitwise IEEE oracle,
  включая lengths/tails до 64 KiB и unaligned inputs; 8 concurrent first-use
  checks, 65 хвостов у protected page. Linux проверен с GCC UBSan.
- Реальный native Windows **production `configure()`**, retail PAK и retained
  RU package: принято **1404 targets**, 12.493 s, из них полный RPK hash
  11.622 s; guest allocation/execution не было. Это наблюдение новой версии,
  не отдельный before/after замер.
- Injected read failure → `source input read failed`; изменение последнего
  байта полного returned source → `actual RPK hash drift`; ELF drift →
  `actual ELF hash drift` **до любых RPK reads**. Ни один отказ не публикует
  targets/guest allocations; повторный configure отказан во всех случаях.
- Receipt binds source hashes; sources/support стабильны, original data
  size/mtime не изменились. SHA production `.cpp` и mirror совпадают:
  `e72d3f5b8ad00a5b980238dcf79ec15a684f5ab8d4f843b6a9733295037ad14c`.

Дополнительные actual-caller gates:
`logs/agent-runs/at1-pak-callers-98e37a7393324810a8b362c689c1ae4e/kept/out/callers.txt`:
**47 passed, 1 skipped, 39 subtests passed** в native FILEIO/audio-file seam,
text-bootstrap и build-bindings modules. Skip — opt-in real audio source audit,
не пропущенный CRC/native reader gate. Audio-file tests проверяют staging и
публикацию, не качество слышимого звука.

Все сборки/тесты выполнены через `agent-storage` и `agent-python`; retained
только компактные receipts/probe source, временные EXE/objects удалены wrapper.

## Границы

- WGPU/FXC shader startup остаётся отдельной крупной наблюдаемой затратой;
  GPU/UI files здесь не менялись.
- Full game launch, новый PLAYER export и whole-boot acceptance не выполнялись.
  Папка `releases/native-first-engine/PLAYER` не запускалась и не изменялась.
- SPU/ADX/DSP/audio fidelity и AV-sync не менялись и не заявляются проверенными.
- Исходные retail/ISO/saves/configs не изменены; dependencies/global settings,
  paid routes, commits/push не использовались.

## Проверка native positioned-read backend: не принят

В существующем `Pak` реализован и проверен эксперимент: Windows
`CreateFileW` / синхронный `ReadFile` с явным 64-битным offset и POSIX
`open` / `pread`, без нового filesystem owner, executor, cache, async queue
или ослабления mutex. Один OS request ограничен 64 KiB; short reads
собираются до точного размера, POSIX `EINTR` повторяется. Header/index,
CRC32/IEEE, cache publication после полной проверки и наружные исключения
оставались на прежнем владельце. Это была замена physical backend реального
`disc.cpp → Pak` consumer, не новая неиспользуемая подсистема.

**В production оставлен прежний `ifstream` + 64-KiB filebuf:** измерение
не подтвердило выигрыш для целевого native Windows consumer. Экспериментальные
изменения `.hpp/.cpp` восстановлены побайтово к состоянию перед этим опытом;
существующий slicing-by-8 и все предыдущие изменения сохранены. Runtime
mirrors, `disc.cpp`, raw-ISO compatibility path, FILEIO staging и hash/binding
owners не менялись. Нового build input или mapping нет.

### Полный actual-RPK scan, чередование A/B

Тот же readonly retail PAK и actual consumer chain, что выше:
`prepare_direct_disc → disc::open → Pak::read → disc_rpk_source → source_hash`.
Windows использует существующий llvm-mingw, `-O3 -static`, CNG SHA-256;
Linux — GCC `-O3`, существующий portable SHA-256. Межплатформенные full-hash
CPU timings поэтому напрямую не сравниваются. В Windows выполнено **A/B/A/B/A/B**,
в Linux **A/B/A/B**. A — текущий `ifstream`, B — native positioned reads.
Physical timer охватывает **seek + read** у A и полный positioned-read loop у B;
CRC измеряется отдельно. Production instrumentation не добавлена.

| Платформа / sample | Backend | Physical, s | CRC, s | Full source hash component, s |
|---|---|---:|---:|---:|
| Windows A1 | ifstream | 12.615917 | 0.612821 | 13.925679 |
| Windows B1 | ReadFile | 11.652469 | 0.584479 | 12.909805 |
| Windows A2 | ifstream | 10.718515 | 0.579900 | 11.965362 |
| Windows B2 | ReadFile | 10.980194 | 0.585567 | 12.240796 |
| Windows A3 | ifstream | 10.685468 | 0.579235 | 11.932050 |
| Windows B3 | ReadFile | 10.942720 | 0.591892 | 12.215355 |
| Linux A1 | ifstream | 0.172727 | 0.504391 | 4.561747 |
| Linux B1 | pread | 0.156145 | 0.497779 | 4.554945 |
| Linux A2 | ifstream | 0.232091 | 0.502845 | 4.585620 |
| Linux B2 | pread | 0.166698 | 0.499870 | 4.637198 |

Медиана Windows physical: **10.718515 → 10.980194 s**, то есть у кандидата
на **0.261680 s / 2.44% больше**, а не выигрыш. Медиана полного компонента:
**11.965362 → 12.240796 s** (+2.30%). Первая пара сама по себе выглядела бы
положительно, но в следующих двух соседних парах ReadFile медленнее; это
важно не скрывать за прогревом/вариацией UNC.

Linux physical: **0.202409 → 0.161422 s** (−20.25%, всего **0.040987 s**),
при отсутствии выигрыша полного компонента: **4.573684 → 4.596071 s**.
Этот небольшой абсолютный выигрыш одной границы не оправдывает платформенную
ветку и ручное владение handles при отсутствии выигрыша целевого Windows пути.
Это наблюдения на shared host с прогретым OS cache, не доказательство
статистически значимой регрессии или превосходства STL на любом носителе.

Во **всех десяти** scans одинаковы:

- 1 366 632 448 логических RPK bytes и SHA-256
  `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784`;
- 20 854 source calls, 20 854 exact physical block reads и CRC calls;
- 1 366 687 744 requested exact physical/CRC bytes, включая края RPK extent;
  это не счётчик OS readahead или фактического device traffic;
- исходные reader/consumer sources стабильны на время замера;
  size/mtime retail PAK и ELF не изменились.

Receipt и исходники обоих вариантов/probe:
`logs/agent-runs/at1-positioned-measure-ae925b16ab4f45af84d99c976879c669/kept/out/`.
Native candidate сохранён **только как диагностический исходник** в receipt,
не включён в runtime или build graph.

Кандидат отдельно прошёл два console platform cases — Linux/GCC UBSan и native
Windows: Unicode path, повторное open/failed open, CRC failure/retry, short-read
с последующей ошибкой и повторным чтением, post-open truncation/retry,
1280 concurrent logical reads и index больше одного OS request. POSIX также
проверял injected `EINTR`. Реальные successful bytes читались через OS APIs;
shim только ограничивал short reads / вводил ошибку. Cache hit сохранял ранее
проверенные bytes, а не публиковал изменённые bytes; как и прежде, cache не
является монитором внешних записей. Новых гарантий неизменности источника нет.
Результат: **2 passed**, receipt
`logs/agent-runs/at1-positioned-new-tests-fe426157ff3343f9aa31bf91270ef2c1/`.
Временные тесты кандидата после отказа не оставлены в production test family.
Их исходники сохранены в receipt проверки ниже.

Оставленный production backend заново прошёл **37 Linux/GCC UBSan + 37 native
Windows reader tests**, а также **2 CRC platform cases** с bitwise oracle и
protected-page tails. На readonly retail PAK обе платформы выполнили metadata
probe, actual ISO9660/BOOT2/CDVD read, explicit bootstrap и auto-parent bootstrap
(ELF 9 974 324 bytes). Reader и mirrors побайтово совпадают с исходным состоянием.
Итоговый receipt:
`logs/agent-runs/at1-positioned-resume-checks-812d898bac2344b89f2b209f365d9f56/kept/out/checks.json`.
Это **reused partial evidence**, не один непрерывный green run: после уже
успешных 37/37 tests произошёл `WSL UtilAcceptVsock` до запуска retail Windows
probe; harmless native control затем прошёл, и повторены только неисполненные
Windows retail probes и CRC cases. Исходный failed receipt сохранён в
`logs/agent-runs/at1-positioned-final-checks-8a4582611b1e40ebbe64b90695d82f21/`.
Final receipt подтверждает стабильность inputs и size/mtime исходных данных.

Никакого whole-boot, cold-disk, native-local-NTFS, gameplay, GPU, live audio
или нового PLAYER build/export здесь не измерялось. Из этих результатов нельзя
заявить полное удаление IOP или универсальную бесполезность positioned reads;
они обосновывают только отказ от этой конкретной замены на проверенном пути.
