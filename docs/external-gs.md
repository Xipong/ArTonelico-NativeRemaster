# Опциональный standalone PCSX2 GS

## Статус и граница

Реальная source-интеграция в **приватном** `builds/ArTonelicoNative/private/runtime-port`.
Пустой `PS2_GS_BACKEND` сохраняет существующие wgpu/software маршруты, включая
ранее принятые video/IPU изменения. EE-AOT, собственные IOP, VIF/VU, scheduler,
ввод, звук, оригинальные игровые данные и memory cards не заменены.

**Интегрированный запуск игры и HD matches этим изменением не проверены.**
Независимый standalone DX11 component smoke принадлежит другой проверке
([gs-bridge-smoke.md](gs-bridge-smoke.md)); он не доказывает этот игровой маршрут.
Полную сборку/перелинковку и игровые запуски выполняет основной интегратор.

## Конфигурация — только явные Windows-пути

| Переменная | Контракт |
|---|---|
| `PS2_GS_BACKEND` | Пусто — baseline; ровно `pcsx2` — внешний GS. Другие значения — ошибка. Выбор фиксируется на процесс. |
| `PS2_PCSX2_GS_DLL` | Обязательный абсолютный UTF-8 Windows-путь к DLL с API v4 **и расширением ниже**. Загрузка через `LoadLibraryW`, символы через `GetProcAddress`. |
| `PS2_PCSX2_GS_RESOURCES` | Обязательный существующий каталог с `shaders/`. |
| `PS2_PCSX2_GS_CACHE` | Обязательный явно заданный writable каталог; создаётся при необходимости, запись проверяется собственным delete-on-close файлом. |
| `PS2_PCSX2_GS_TEXTURES` | Необязательный существующий каталог pack либо `replacements`; пусто — replacements выключены. Полный исходный pack не копируется. `;`, CR/LF в имени отвергаются из-за options-протокола DLL. |

Пути вида `C:\Games\ArTonelico\gs\pcsx2gs.dll` и Windows UNC допустимы;
Linux `/mnt/c/...`, относительные пути и drive-relative `C:foo` не принимаются.
Никакого пути автора на `H:` или поиска случайной DLL в текущем каталоге нет.
Недоступный выбранный backend, неверный ABI/экспорт, ресурс или cache — явная
ошибка с ненулевым кодом, **не fallback**. `PS2_SDL_RENDERER` несовместим с этим
выбором. Старый `PS2_GS` относится только к baseline.

`PS2_WINDOW_WIDTH`/`PS2_WINDOW_HEIGHT`, `PS2_FULLSCREEN` и `PS2_SCALE=1..6`
сохраняют свой смысл: drawable/output и internal scale независимы. Resize передаёт
только физический client size в DLL, не вызывает изменение scale. Нулевой размер
при minimize игнорируется. Размеры и достаточность VRAM/GPU требуют игровой приёмки.

**640×448 — raw framebuffer, не физическое соотношение экрана.** DLL открывается
с `stretch=0`; явное `widescreen=0/1` выбирает физические 4:3/16:9 в закреплённом
Fixer `Bridge::Open`, который также заполняет `CurrentAspectRatio`. По умолчанию
это 4:3 с полями, а не растяжение до 640:448. `--widescreen` — явные 16:9;
правильность игровой камеры таким переключателем не доказывается.

## Обязательный маленький экспорт DLL

У неизменённого Fixer `c5a71482dd99f1351bd1ac9d9549098645ddf12c` есть
`pcsx2gs_get_api(4)` и **отдельный** `pcsx2gs_gif_path`, но нет нужного reset export.
Проектный [external-gs-fixer-extension.patch](../patches/external-gs-fixer-extension.patch)
добавляет только:

```cpp
extern "C" __declspec(dllexport)
void pcsx2gs_gif_soft_reset(uint32_t mask) {
    if (g_open && g_gs_renderer)
        GSgifSoftReset(mask & 7u);
}
```

Маски: PATH1=1, PATH2=2, PATH3=4, все=7. Сохраняется C-ABI таблица v4, новый
C++ ABI или экспорт struct не нужен. Это PCSX2 GIF soft reset, включая его штатную
инвалидацию transfer direction/Q; **не** замена VRAM, full renderer reset или
`load_vram` для исправления partial tag. Shared Fixer здесь не изменён. Интегратор
применяет patch к своей writable/private GS-копии, пересобирает DLL и заново
привязывает source/artifact. Ранее собранный DLL без этого экспорта намеренно
отвергается; его старый component smoke не является проверкой нового экспорта.

## Конкретные source-швы

- `gif::out` остаётся **после** native MSKPATH3 hold/release. Render queue сохраняет
  raw PATH1/2/3, копирование сообщения и порядок, включая heap-spill. `gif::render`
  передаёт поток в отдельный per-path export, не в merged `api.gif`.
- Native `walk` продолжает хранить per-path partial tags, busy/tag counters.
  `ExternalSink` учитывает только реальные primitive assembly/kicks; он **не**
  вызывает native GS drawing-register executor, VRAM transfers или rasterizer.
  Это не второй полный программный GS. Native SIGNAL/FINISH/LABEL и transfer scan
  остаются на producer/EE стороне; добавлен scanner для nonqueued режима.
  FINISH по-прежнему проходит родной delayed event и CSR/IMR/INTC.
- Полный `Pcsx2GsPrivRegs` (15 regset1 + CSR с FIELD, IMR, BUSDIR, SIGLBLID)
  включён в `DisplayRegs` **до `kPresent` enqueue**. Render использует только этот
  payload; изменение глобальных значений позже не меняет уже отправленный кадр.
- `read_image` при внешнем GS всегда ставит native synchronous `kDownload` barrier.
  После предшествующих GIF/TRXDIR вызывается настоящий `api.read_fifo`; software
  VRAM, historical download cache, async refresh и native `exact_download` обходятся.
  Переносимые данные/результаты при необходимости копируются в aligned-16 storage.
- GIF reset и runaway marker используют soft-reset mask; marker `0x100`/kick address
  никогда не попадает в DLL как path/qwc. CSR.RESET сбрасывает drawing environment
  через `api.reset`, синхронизирует scanner/parser, **не сбрасывая native MSKPATH3
  и не выбрасывая held FIFO**. Только полный machine reset очищает 4 MiB через
  `load_vram`; CSR и GIF reset этого не делают.
- SDL отдаёт настоящий Win32 HWND. Все DLL open/GIF/reset/FIFO/vsync/resize/close
  выполняются на **одном window/render owner**, проверяемом по thread id.
  Внешний выбор возвращается из `gs::init` до wgpu initialization; SDL renderer
  тоже не создаётся. Host использует существующую очередь, звук и input loop.
- Shutdown всегда ставит VU fence даже при пустой input ring (последняя output batch
  ещё может быть unpublished), публикует её до fence acknowledgement, дренирует render
  queue и вызывает `GSclose` на owner до `SDL_Quit`. DLL оставляется resident до
  завершения процесса: Fixer регистрирует собственные process-CRT atexit callbacks.
  Отправленные GIF qwords, реальные primitive kicks, vsync submissions и FIFO qwords
  диагностируются отдельно; это **не** доказательство видимых кадров/HD matches.

## Ограничения и запускаемый оконный маршрут

- **Cold boot only.** Native savestate save/load (включая F5/F8) отвергаются в начале
  `machine_state`, **до изменения EE/RAM/IOP при load**. Native save файлы не
  перезаписываются. Обычные игровые memory cards продолжают родной маршрут.
- **Headless и `--frames-dir` не поддерживаются.** `--frames-dir` отвергается явно,
  в том числе вместе с `--window`. Без HWND первый GS operation завершается с
  указанием `--window`. `display/copy_frame` возвращают false и очищают output,
  а не читают stale software/wgpu VRAM. Hidden HWND/copy-frame здесь не изобретены.
- F1 quick menu и F2 native picture-look фильтры не перенесены на DLL: выводится
  notice в title; невидимое меню не удерживает EE. F11/fullscreen, resize,
  keyboard/controller и audio сохранены. F9 report не получает native screenshot.
- Replacements включены on-demand: precache/prefetch/dump off, два loader threads,
  CPU cache/retained replacement budget 256 MiB, upload budget 16 MiB per vsync.
  DoD particle/static-page/CG profiles не выбираются. Исходные BC3 DDS не меняются.
  **SLUS-21445 pack против JP SLPS-25604: measured matches пока нет.** Путь и
  upscale не доказывают replacement sampling, покрытие, 4K качество или региональную
  совместимость; не переименовывать pack для маскировки различий.

Пример **после пересборки DLL с расширением**, в native PowerShell. Заменить
`C:\Games\ArTonelico` на свою установленную/private папку и указать отдельную
probe memory card; это пример конфигурации, не выполненный игровой запуск:

```powershell
$root = 'C:\Games\ArTonelico'
$env:PS2_GS_BACKEND = 'pcsx2'
$env:PS2_PCSX2_GS_DLL = "$root\gs\pcsx2gs.dll"
$env:PS2_PCSX2_GS_RESOURCES = "$root\gs\resources"
$env:PS2_PCSX2_GS_CACHE = "$root\probe\gs-cache"
$env:PS2_PCSX2_GS_TEXTURES = '' # сначала без HD
$env:PS2_WINDOW_WIDTH = '1920'; $env:PS2_WINDOW_HEIGHT = '1080'
$env:PS2_SCALE = '2'
& "$root\ArTonelico.exe" --disc 'C:\path\to\original-jp.iso' --window --ntsc --frames 14400 --memcard "$root\probe\card.ps2" --no-record
```

Для HD следующий запуск может задать **прямо исходный** существующий
`...\SLUS-21445\replacements` в `PS2_PCSX2_GS_TEXTURES`, без копии 4.38 GB.
Настоящие hash matches и A/B pixels проверяет интегратор отдельно. Оконный маршрут
можно запускать на уже проверенном private WinSta0 desktop через родительский
`tools/windows_private_launch.ps1`, без `SwitchDesktop`/focus/input; новый launcher
в этой работе не создавался.

## Архив игры без повторной компиляции

`PS2_GAME_LIB` — новый CMake cache FILEPATH, по умолчанию пустой. Внутри
`if(PS2_GENERATED)` непустое значение создаёт `ps2game STATIC IMPORTED` с
`IMPORTED_LOCATION` и интерфейсной зависимостью `ps2runtime`. Пустое сохраняет
старые generated units/lowopt/includes/flags. Это **не** механизм проверки cache:
ELF, generator output, compiler/flags и transitive generated headers проверяет
родительский `tools/build_windows.py --game-cache`. Runtime с renderer-изменениями
пересобирается; второй generated-game compiler не запускается.

`patches/native-external-gs.patch` — **incremental**, поверх уже применённых
`native-resolution.patch` и `native-ipu-decode.patch`, не вместо них. Приватное
дерево уже содержит изменение; повторно применять patch к нему не надо. Source
binding/новый build receipt обновляет основной интегратор, не этот worker.

## Выполненные focused-проверки

Все compiler outputs/fixtures находились в `agent-storage` и удалены по завершении:

- Реальные native `gs.cpp`/`gif.cpp`/`queue.cpp` с fake DLL boundary: interleaved
  partial paths, PATH3 masking/order, own-message byte ownership, SIGNAL/LABEL,
  scheduled FINISH, полный enqueue snapshot, повторный свежий synchronous FIFO,
  separate resets, CSR mask/held-data preservation, nonqueued runaway scanner reset,
  explicit stale-copy refusal и unselected software primitive path — PASS.
- Native Windows llvm-mingw **22.1.8**, C++20, `PS2_GPU` и настоящие SDL/wgpu headers:
  syntax PASS для external.cpp, gs.cpp, gif.cpp, system.cpp, host/window.cpp.
  После последнего scanner/reset исправления gs.cpp/gif.cpp проверены повторно.
- Production Windows loader/transport + маленькая **fake v4 DLL без HWND/GPU**:
  UTF-8/UNC/пробелы в путях, aligned GIF/FIFO, 4:3/16:9 options, scale/resize,
  full-vs-CSR-vs-parser reset, owner guard, empty baseline, missing export/bad ABI,
  bad/relative paths, nonwritable cache и option-delimiter refusal — PASS.
  Это не повтор component GPU smoke и не игровой запуск.
- CMake imported/default generated-source configure, interface runtime dependency,
  incremental patch application поверх двух reviewed patches с byte equality — PASS.
  Extension patch `git apply --check` к закреплённому неизменённому Fixer — PASS.
- `git diff --check` — PASS. Защищённые parent files вне пересечений (GPU/video
  header, keymap/menu, HW/IPU) совпали с parent binding. Общие SDK/Fixer/runtime,
  сборочные/probe tools, bindings/MODLOG, native smoke child и пользовательские
  данные не изменялись.

Повторяемый focused runner (6 test methods; Windows branches требуют переменную):

```bash
/home/xipong/agent-work-main/scripts/agent-storage run --task at-external-gs-tests -- \
  env WINDOWS_CXX=/home/xipong/agent-work-main/toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe \
  /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/test_external_gs.py
```

Остаётся: применить export patch в private GS source и пересобрать DLL, обновить
source binding, перелинковать runtime с проверенным game archive, принять настоящий
оконный cold boot/диалог/ввод/звук/resize/reset и затем HD matches. Распространение
Fixer/PCSX2 GS требует отдельного соблюдения GPL/source obligations; DLL не является
автоматическим обходом лицензии.
