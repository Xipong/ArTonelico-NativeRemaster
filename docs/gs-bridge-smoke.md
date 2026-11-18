> Historical checkpoint: this document records its original revision. The current supported build and removed routes are described in [native-only-pipeline.md](native-only-pipeline.md). Commands for retired backends below are not current instructions.

# Smoke-клиент C ABI standalone PCSX2 GS

`native/gs_bridge_smoke.cpp` — самостоятельный **Windows x64 console EXE**, который динамически загружает GS DLL и рисует синтетическую сцену через её настоящий DX11 renderer. Он не линкуется с PCSX2 C++ internals, не запускает EE/IOP, не читает игру и не отправляет пользовательский ввод.

**Текущая проверка: реальный C-ABI/DX11 GPU smoke PASS.** MSVC DLL успешно загружена llvm-mingw-клиентом на RX 6800 XT в отдельном Win32 desktop без переключения input desktop. Оба scale, фактические BMP dimensions/RGB, FIFO 2+6 qwords и read_local прошли. Это синтетическая сцена; запуск Ar tonelico и HD-совпадения проверяются отдельно. Существующий `test/GSTest.cpp` не использован: он вызывает C++ internals и содержит непереносимый путь к ресурсам.

## Закреплённый контракт

Источник: `w1284603830/PS2Recomp-Fixer@c5a71482dd99f1351bd1ac9d9549098645ddf12c`, локальный read-only каталог:

```text
/home/xipong/agent-work-main/toolchains/ps2-gs-fixer/third_party/src/pcsx2gs/pcsx2-gs
```

Прочитаны `include/pcsx2gs_api.h`, `compat/Bridge.cpp`, `test/GSTest.cpp`; размеры сверены с `GSRenderer::SaveSnapshotToMemory`, `GSPCRTCRegs::GetResolution/SetRects` и defaults `compat/Pcsx2ConfigGS.cpp`.

Клиент включает **настоящий header**, а не собственную копию таблицы. `LoadLibraryW` получает обязательный абсолютный `--dll`; фактически загруженный module path сверяется с ним. По `GetProcAddress` обязательны:

- `pcsx2gs_get_api`: запрос строго версии **4**, проверка версии таблицы и всех её function pointers;
- `pcsx2gs_gif_path(uint32_t path, const uint8_t* data, uint32_t qwc)`: отдельный экспорт из `Bridge.cpp`, отсутствующий в header. Нет fallback к merged `api.gif`.

Все GS-вызовы, создание HWND и message pump выполняются на одном main thread. Буферы GIF имеют `alignas(16)` на каждом qword; FIFO/read_local — отдельные 16-byte-aligned массивы. Данные не передаются через границу CRT на освобождение в DLL.

## Сборка только клиента

Существующего Windows llvm-mingw достаточно; import library GS и MSVC/SDK для **этого EXE** не нужны. DLL остаётся отдельной MSVC-сборкой родителя. Ниже точная команда для PowerShell; `$BuildOut` должен указывать на отдельный owned output, не на build tree DLL:

```powershell
$Work = '\\wsl.localhost\Ubuntu-24.04\home\xipong\agent-work-main'
$Cxx = "$Work\toolchains\llvm-mingw\llvm-mingw-20260616-ucrt-x86_64\bin\clang++.exe"
$Gs = "$Work\toolchains\ps2-gs-fixer\third_party\src\pcsx2gs\pcsx2-gs"
$Source = "$Work\projects\ArTonelicoNative\native\gs_bridge_smoke.cpp"
$BuildOut = 'C:\GS smoke build\client only' # пример отдельного owned output
New-Item -ItemType Directory -Force -Path $BuildOut | Out-Null
& $Cxx --target=x86_64-w64-windows-gnu -std=c++20 -O2 `
  -Wall -Wextra -Werror -static -municode "-I$Gs\include" `
  $Source -o "$BuildOut\gs_bridge_smoke.exe" -luser32 -lole32
if ($LASTEXITCODE -ne 0) { throw "Client compile failed: $LASTEXITCODE" }
```

Локально выполнена эквивалентная compile/link команда через `scripts/agent-storage run --task gs-bridge-smoke`, с Windows-путями от `wslpath -w` и private native `TEMP/TMP`. Выходная папка специально содержала пробелы. Компилятор: **Clang 22.1.8**, результат **PE32+ console x86-64**, exit **0**, без warnings при `-Werror`. Сначала был исправлен compile error объявления DPI API: исходник теперь явно задаёт Windows 10 `WINVER/_WIN32_WINNT`.

Сохранены только EXE и компактный receipt/log:

```text
/home/xipong/agent-work-main/logs/agent-runs/gs-bridge-smoke-272a5d545e0947c3a4641a649fe80070/
  receipt.json
  kept/out/native client with spaces/gs_bridge_smoke.exe
```

SHA-256 исходника: `171e8e27d505ea16c64f6fb0b14c30a4b3e56f43496606346edc082e3bcaa262`.
SHA-256 EXE: `70a3cb7dd05710459de7ebab1fb0633f9a788506cef52b4abff49ea1da189988`.
PE imports проверены: только Windows/UCRT, **без GS import library и без внешней libc++/libunwind DLL**. Это статическая проверка артефакта, не факт загрузки GS DLL.

## CLI и владение запуском

```text
gs_bridge_smoke.exe --dll <absolute.dll> --resources <absolute resources dir>
  --cache <absolute writable dir> --output <absolute fresh output dir> [--frames 60]
```

Все четыре пути обязательны и должны быть абсолютными Windows/UNC-путями. Пробелы поддерживаются обычным quoting/передачей аргументов массивом. `--resources` — каталог, **содержащий `shaders/`**, не сама папка shaders. `--cache` создаётся при необходимости и проверяется на запись. `--output` создаётся при необходимости, должен отличаться от resources/cache; существующие одноимённые результаты не перезаписываются. Для повторного запуска нужен новый output. Допустимо `--frames 12..600`, default **60 vsync на каждый scale**, не 60 на весь процесс. Отдельных `--scale` и `--seconds` нет: оба масштаба обязательны.

Пример обычного запуска **только для владельца launches**; путь DLL в примере заменить фактическим результатом родительской сборки:

```powershell
$Work = '\\wsl.localhost\Ubuntu-24.04\home\xipong\agent-work-main'
$Client = "$Work\logs\agent-runs\gs-bridge-smoke-272a5d545e0947c3a4641a649fe80070\kept\out\native client with spaces\gs_bridge_smoke.exe"
$Dll = 'C:\GS build\pcsx2gs.dll' # пример: заменить фактическим абсолютным путём
$Resources = "$Work\toolchains\ps2-gs-fixer\third_party\src\pcsx2gs\pcsx2-gs\resources"
$Cache = 'C:\GS smoke\cache files'
$Output = 'C:\GS smoke\run 001'
& $Client --dll $Dll --resources $Resources --cache $Cache --output $Output --frames 60
if ($LASTEXITCODE -ne 0) { throw "GPU smoke failed: $LASTEXITCODE; inspect $Output" }
```

Требуются Windows 10 с PMv2 DPI API или новее и работоспособный DX11 GPU/driver. GS DLL может требовать поддержку CPU ISA, выбранной её сборкой. Соседняя папка DLL добавляется через `AddDllDirectory`; process-local default search исключает случайную загрузку зависимостей из cwd.

### Приватный Win32 desktop

Клиент создаёт настоящий видимый HWND, без `WS_VISIBLE` при создании, затем `ShowWindow(SW_SHOWNOACTIVATE)`; используются `WS_EX_NOACTIVATE`, `WM_MOUSEACTIVATE -> MA_NOACTIVATE`. Нет `SetForegroundWindow`, `SendInput`, переключения desktop или опроса/управления чужим вводом.

Для полной изоляции показа родитель может создать private desktop через `CreateDesktopW` в `WinSta0` и **запустить процесс сразу** с `STARTUPINFO.lpDesktop = L"WinSta0\\<owned-name>"`. Не вызывать `SwitchDesktop`/`SetThreadDesktop` в клиенте и не переключать input desktop пользователя. Держать desktop handle до завершения процесса, потом закрыть. Console EXE можно запускать с redirected stdout/stderr и `CREATE_NO_WINDOW`: это подавляет console window, но не нужный renderer HWND. Не использовать minimized/hidden renderer HWND как замену private desktop. Рекомендуемый внешний timeout — 60 секунд; таймер внутри клиента ограничивает число vsync, но не может прервать зависший синхронный D3D/DLL call.

## Сцена, пути GIF и физические размеры

Один open на scale **1**, затем `set_scale(2)` в той же сессии и повторная отрисовка. Клиент задаёт framebuffer PSMCT32, FBP=0, FBW=10, progressive 640×448; CSR.FIELD остаётся фиксированным, чтобы не вызвать эвристику interlace искусственным переключением поля. Фильтры/OSD/menu/replacements/particle profile выключены явно; никакой pack или game profile не выбирается.

На каждом кадре:

1. PATH3: состояние GS и полный синий sprite 640×448, RGB **(16,48,144)**.
2. PATH2: только GIFtag и PRIM красного sprite, тег остаётся незавершённым.
3. PATH1: полный зелёный sprite, rectangle **[340,600) × [180,400)**, RGB **(32,192,64)**.
4. PATH2: продолжение старого тега без нового GIFtag, RGBAQ и две вершины красного sprite **[100,300) × [100,250)**, RGB **(224,32,32)**.
5. `api.vsync` с полным `Pcsx2GsPrivRegs`, message pump и `Sleep(16)`.

Это проверяет независимость tag state PATH1/2/3, включая continuation PATH2 через чужой путь. Sprite rectangles не пересекаются. Нет host→local upload, `load_vram`, software framebuffer или CPU shadow renderer.

| Артефакт | Проверяемый физический размер | Размер файла |
|---|---|---|
| `scale1.bmp` | **640×448** | **860214 B** |
| `scale2.bmp` | **1280×896** | **3440694 B** |
| `scale1-fifo.bin`, `scale2-fifo.bin` | 3 patches × 8×4 pixels × 4 B | **384 B каждый** |
| `scale1-local.bin`, `scale2-local.bin` | те же patches, другой API | **384 B каждый** |
| `smoke-report.txt` | пути, API, HWND/PID/client size, стадии, verdict | текст UTF-8 |

Запрошенная client area окна — 1280×896 при обоих scale; фактическая физическая client area пишется в report и передаётся `open/resize`. **Размер окна не является размером снимка.** `Bridge::Snapshot` вызывает `GSSaveSnapshotToMemory(0,0,false,false,...)`, то есть без aspect correction и window scaling. Поэтому 4:3-высота 480/960 или просто неизменный 1280×896 на обоих scale не принимаются. Реальный запуск подтвердил именно 640×448 и 1280×896, а также RGB обеих картинок.

После `snapshot != 0` клиент повторно читает фактический BMP, проверяет полную длину, 24-bit uncompressed bottom-up header и точные dimensions. Дополнительно сравнивает по 5×5 interior pixels в синей/красной/зелёной области с tolerance **±2 на RGB channel**; пустой/чёрный/неправильный кадр не становится PASS только по return code.

## Настоящий local→host FIFO/readback

На **каждом scale**, до snapshot, читаются 8×4 patches с origins **(32,32)**, **(160,150)**, **(400,220)** — blue/red/green. Для каждого через PATH3 отправляются BITBLTBUF **SBP=0, SBW=10, SPSM=PSMCT32**, TRXPOS SSAX/SSAY, TRXREG RRW=8/RRH=4, **TRXDIR=1**. Затем `api.read_fifo` вызывается на **2 + 6 qwords** с выровненными destination offsets. Это продолжение одной local→host передачи, не копия картинки клиента.

В закреплённом Bridge маршрут — `ReadFifo -> GSInitAndReadFIFO -> InitReadFIFO/ReadFIFO -> InvalidateLocalMem` HW renderer/texture cache. Содержимое региона создано GIF draws, а не загружено CPU. Первый FIFO выполняется до любого `read_local`/snapshot, которые могли бы сами синхронизировать память. Для каждого patch затем отдельно вызывается `read_local` с теми же регистрами; проверяются byte count **128**, точное равенство всех возвращённых байтов FIFO/local и точное ожидаемое RGB каждого из 32 pixels. Sentinel buffers различаются (`CD`/`A5`), чтобы no-op не прошёл сравнением двух нулевых массивов. Alpha сохраняется и сверяется между API, но не навязывается как контракт экранной opacity.

BIN содержат подряд **blue, red, green**, по 128 B: row-major RGBA bytes в native GS coordinates, **не** swizzled 4 MiB VRAM и **не** upscale screenshot. У scale2 координаты FIFO остаются native: GS local memory не удваивается. Это реальный DLL FIFO-check, а не утверждение о совместимости игровых download-cache/barrier веток. Тест не покрывает PSMCT16/24/CLUT, VRAM wrap, SIGNAL/FINISH interrupts, reset частичного GIF, savestate или all-path DMA scheduling.

## Успех, ошибки и границы доказательства

Успех: exit **0** и финальная строка:

```text
RESULT PASS synthetic_gpu_c_abi=PASS scales=1,2 fifo=PASS read_local=PASS snapshots=PASS game=NOT_TESTED hd=NOT_TESTED
```

Перед ней ожидаются `API version=4 ...`, две `VSYNCS scale=... count=60 ...`, шесть `READBACK ... rgb=PASS ... local_equal=PASS` и две `SNAPSHOT ... rgb_grid=PASS`. `--help` возвращает 0 без DLL/HWND; запуск без аргументов — usage/exit 2, а не PASS workload.

Любой отсутствующий экспорт, неподходящая таблица, open failure, ошибка HWND, snapshot return 0/неправильный BMP, несовпадение RGB/размера/readback, невозможность записи или закрытие/minimize окна до завершения дают **exit 1**, `RESULT FAIL` в stderr и в report, если он уже открыт. Ошибка до открытия report остаётся только в stderr; аппаратный fault/crash/hang DLL не гарантирует строки FAIL, поэтому родитель обязан проверять process exit/timeout, не только наличие файлов. Частичные результаты не удаляются и не выдаются за успех.

Известное ограничение пути: клиент принимает wide CLI и передаёт API paths как UTF-8; **пробелы не теряются**. Но закреплённый BMP writer DLL использует узкий `std::fopen(path,"wb")`, а не Windows wide file API. Для output с не-ASCII символами Unicode-совместимость самой DLL не доказана; для smoke используйте ASCII-компоненты, пробелы разрешены. Если DLL не может открыть путь, клиент должен упасть, а не молча сохранить в другой каталог. PNG-путь/DoD capture экспорт не нужен и не проверяется.

**Наблюдавшийся запуск:** `logs/agent-runs/gs-private-smoke-433efb5b85fa43dba7e661eeffca145f/kept/out/gs-smoke.zip`, CRC архива проверена. Native launcher зафиксировал PID 36984, exit 0, timeout false, отдельный desktop `WinSta0\ArTonelico_6adfc4a0900c45998d9c4c677b316271`; процесс завершён. Проверены динамическая MSVC DLL ↔ llvm-mingw EXE совместимость, RX 6800 XT/DX11 execution, per-path continuation, оба реальных FIFO/read_local и BMP scale1/scale2. Снимок scale2 дополнительно просмотрен: синий фон, отдельные красный и зелёный sprites, без чёрного кадра. Компактные материалы: `builds/ArTonelicoNative/private/evidence/gs-cabi-smoke`.

Этот результат — синтетическое GPU/C-ABI/readback evidence, **не** Ar tonelico SLPS-25604 game acceptance, не соответствие 4807 BC3 DDS ключам JP-региона, не HD-detail/4K acceptance и не готовность русификации. Игровая интеграция проверяется отдельно.
