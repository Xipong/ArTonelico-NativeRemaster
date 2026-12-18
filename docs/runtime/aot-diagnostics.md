# Static AOT diagnostics and frame capture

Use the source-built diagnostic host with an installed game-data directory
and an isolated memory card. For [PLAYER](../player/README.md), use the
checkpoint tests below.

The diagnostic host accepts repeated
`--frame-at <frame>` arguments alongside `--frames-dir`. Set `--frame-every 0`
to capture only those selected frames. Example in PowerShell, with the host
built in `build/diagnostic`:

```powershell
New-Item -ItemType Directory -Force qa-capture/screens | Out-Null
build/diagnostic/ps2run.exe game-data `
  --user-data qa-capture `
  --memcard qa-capture/card.ps2 --no-record --frames 2500 `
  --frames-dir qa-capture/screens --frame-every 0 --frame-at 1200 --frame-at 2400
```

## Static EE translation

The [native compiler](../../tools/native_compilation.py)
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
