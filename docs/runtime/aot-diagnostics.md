# Offline AOT window capture

The native runtime can save selected EE RAM windows at selected guest frames
for offline inspection. These are developer diagnostic host commands; the
[PLAYER guide](../player/README.md) describes the embedded game entrypoint.
This is disabled unless all three
environment variables below are set:

- `PS2_CAPTURE_AOT_DIR`: destination directory.
- `PS2_CAPTURE_AOT_FRAMES`: comma-separated decimal guest frame numbers.
- `PS2_CAPTURE_AOT_BASES`: comma-separated EE RAM base addresses, in decimal or
  `0x`-prefixed hexadecimal. Each base must be 16 KiB aligned and inside EE RAM.

At each requested frame, the runtime scans each selected window in 16 KiB
increments, skips empty windows, and writes the non-empty prefix up to 4 MiB as
`frame_<10-digit-frame>_<8-digit-base>.bin`. It writes a diagnostic line for
each saved window. The capture request does not change guest memory or execution.
Choose base addresses from the game and state under investigation; the runtime
does not assume addresses for a particular title.

These variables are for the source-built diagnostic host linked with the
game's prepared AOT modules. The shipping PLAYER launcher removes inherited
`PS2_*` variables, so setting them before `ArTonelico.exe` does not enable this
capture. The diagnostic host accepts an installed `game-data` directory; it no
longer opens an ISO. Use an isolated game directory and memory card.

For rendered frames, the diagnostic host also accepts repeated
`--frame-at <frame>` arguments alongside `--frames-dir`. Set `--frame-every 0`
to capture only those selected frames. Example in PowerShell, with the host
built in `build/diagnostic`:

```powershell
$env:PS2_CAPTURE_AOT_DIR = "$PWD/qa-capture/windows"
$env:PS2_CAPTURE_AOT_FRAMES = "1200,2400"
$env:PS2_CAPTURE_AOT_BASES = "0x00100000,0x00200000"
New-Item -ItemType Directory -Force qa-capture/screens | Out-Null
build/diagnostic/ps2run.exe game-data `
  --user-data qa-capture `
  --memcard qa-capture/card.ps2 --no-record --frames 2500 `
  --frames-dir qa-capture/screens --frame-every 0 --frame-at 1200 --frame-at 2400
```

The environment variables select passive capture points only. They do not
compile the captured image or change the registered AOT modules. The PLAYER
has no runtime EE/VU compiler or loadable-code cache.

## Static EE translation

RAM captures are diagnostic evidence only. The [native compiler](../../tools/native_compilation.py)
uses the retail ELF and absolute hexadecimal EE addresses in `--entries`.
A missing dispatch target stops execution and reports the PC. Investigate the
source edge and regenerate the static table before replaying the checkpoint.

The movie checkpoint regression runs PLAYER twice with `AT1_RETAIL_PLAYER`,
`AT1_INSTALLED_GAME_DATA`, `AT1_RETAIL_MOVIE_STATE` (EE 9600) and
`AT1_RETAIL_MOVIE_CARD`. The first run saves at EE 9672. The second loads
that save and compares both captured RGB frames at EE 9720 and 9727 with
continuous play. The test creates separate temporary user directories and copies
the input state and card. [Checkpoint test](../../tests/runtime/test_player_checkpoint.py).

Для проверки ожидающего чтения с начала заставки задайте `AT1_RETAIL_PLAYER`,
`AT1_INSTALLED_GAME_DATA` и `AT1_QA_CARD`. На проверенном маршруте SHA-256
карты — `82e0082b453f5e2caa173c8dfa70f5f57ff0c4235ad15a795c027593401b4f5b`.
Тест `test_opening_read_survives_successive_machine_restores` сохраняет первый
запрос на 365 секторов в кадре 103. Из него создаются ещё два полных состояния
в кадрах 104 и 105. Все три перезапуска сверяют изображения кадров 107 и 150
и число тактов EE в кадре 150 с непрерывным запуском.
