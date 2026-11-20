> Historical checkpoint: this document records its original revision. The current supported build and removed routes are described in [native-only-pipeline.md](native-only-pipeline.md). The old Win32 frontend and its dedicated GUI probe are gone. For a current private-desktop game run, use [`tools/probe_portable.py`](../tools/probe_portable.py) against the embedded `ArTonelico.exe`.

# Native Windows frontend

## Public entrypoints

Ordinary `ArTonelicoLauncher.exe` starts the game without a separate frontend or startup overlay. Open [PC settings through the original System menu](native-system-advanced-settings.md). Game language is **Japanese** by default. This is development source behavior, not a retroactive change to a frozen PLAYER.

F1, Guide, or Select+Start still opens the debug overlay with Settings. Window size, borderless fullscreen, output FPS cap and cursor use real host setters with a 15-second preview. Keep commits; Cancel, closing, focus loss, timeout or persistence failure restores the previous live settings. Aspect and render target apply on cold relaunch. Language/HD editing and automatic restart are not provided in-game.

`--frames`, `--press`, `--snapshot` and diagnostic calls suppress the startup root. `--non-interactive`, `--validate`, `--dry-run` and `--help` remain nonmodal. Explicit `--frontend` retains the old Unicode Win32/GDI frontend for existing developer tools; it is not the requested in-game settings implementation. Its Save/location/UI-smoke contracts below are legacy-only. The launcher retains its existing exclusive card lock and validation throughout the actual game session.

## In-game ownership and current evidence

- `native/at1_player_settings.hpp`, staged byte-identically as `host/at1_player_settings.hpp`, owns the shared UTF-8 parser, key inventory and atomic settings writer. Both launcher and overlay use the same selected `user-data/player-settings.ini`; no competing configuration file was added.
- `host/settings.hpp::Session` owns draft/preview/keep/cancel. `host/window.cpp::set_player_video` performs actual live application and rollback; `menu_command` routes the production menu. `host/quickmenu.*` owns layout, input and existing Mplus glyph rendering.
- The final child checks include Linux/Windows CPU transactions, native object compilation, 36 launcher tests (one real-ISO skip), and a checked CPU panel image. Exact source pins and evidence: `tests/in_game_settings_handoff.json`.
- Parent applied the source-owner inventory changes and ran canonical `tests/test_settings_package.py`: **5 passed**. The source-bound launcher was rebuilt successfully: SHA256 `626eb0596d270a56d56f0266479672e821cb2ccda27f9fbc9bcd396655a78a85`; receipt `logs/agent-runs/at-settings-launcher-0893beba578643dd803aee6a4cb8d1df/kept/out/launcher/launcher-build.json` under the workspace.
- Combined runtime/game link, actual SDL/GPU resize/fullscreen, interactive preview and QA cold restart remain integration gates. Old Win32 Save smoke is not evidence for these gates. Use a fresh isolated PLAYER, ordinary launch without diagnostic flags and existing focus/input permissions; never bypass guards to manufacture acceptance.

## Actual consumers

The table describes launcher/CLI contracts, including retained legacy frontend fields. It is not a claim that every field is editable in the new in-game panel.

| Setting / CLI | INI key | Child consumer |
|---|---|---|
| Resolution profiles / `--profile` | `profile` | FHD 1920×1080, QHD 2560×1440, 4K 3840×2160, Deck 1280×800; independent of native raster target |
| Custom width/height / `--width`, `--height` | `width`, `height` | `PS2_WINDOW_WIDTH`, `PS2_WINDOW_HEIGHT`, positive int32; no artificial 8K clamp |
| Render target / `--render-percent` | `render_percent` | Native `PS2_RENDER_PERCENT=50,75,100,125,150,200` (default 100); no `PS2_SCALE` in this lane |
| Legacy GS multiplier / `--scale` | `scale` | `PS2_SCALE`, 1..6; explicit compatibility path, independent of window profile |
| Aspect / `--widescreen 0` or `--widescreen 1` | `widescreen` | Adds native `--widescreen` only for `1` (partial 16:9; source-bound); default classic 4:3 |
| Window/fullscreen / `--fullscreen` | `fullscreen` | `PS2_FULLSCREEN=0|1` |
| Game language / `--language` | `language` | Japanese: no automatic text packages; RU-opening: existing bundled `.at1ru`/`.at1ui`, fonts, present/proportional consumer |
| Optional HD path / `--textures` | `textures` | `PS2_NATIVE_TEXTURES` (native), existing `PS2_PCSX2_GS_TEXTURES` (legacy); blank disables; no pack copied/bundled |
| Cursor / `--cursor-scale` | `cursor_scale` | `PS2_CURSOR_SCALE=auto|100|150|200`, default `auto` |
| Maximum output FPS / `--fps-limit` | `fps_limit` | `PS2_PRESENT_FPS=0..2147483647`, default 60; 0 unlimited; GUI presets 30/60/90/120/144/165/240/0 and editable positive integer |
| Game speed | `no_limit=0|1` | `PS2_NO_LIMIT`, default 0; separate **normal ~60 Hz game clock** vs **unpaced game/audio speedup** |
| Per-run speed override / `--no-limit` | Does not auto-save | `PS2_NO_LIMIT=1`, never described as independent 144 FPS animation |
| Source / `--game-data`, `--iso` | `game_data`, `iso` | Direct ELF/pak or existing ISO argv, below |
| Player-data directory / `--user-data` | `user_data` in base config/location record | Existing card/cache/log/tmp/game-dir paths; changing selection does not migrate or replace cards |

Maximum output FPS is a **presentation ceiling**, not a promise of new animation frames or a CPU/GPU performance claim. It is independent of the normal game clock; unpaced mode explicitly speeds up gameplay/audio. No dummy audio/graphics controls were added. Advanced renderer, widescreen, skip-opening and custom text package options remain supported through their existing CLI/config interfaces. The GUI preserves those values and refuses the existing RU-opening/custom-package conflict; it never silently rewrites a custom package path.

## Persistence and safety

1. Read existing `config/launcher-defaults.ini`, or explicit `--config`, unchanged.
2. Resolve the portable player-data anchor from that config/default `user-data`, or explicit `--user-data`.
3. Unless `--user-data` is explicit, read the optional one-hop `anchor/player-location.ini` (`[launcher]`, only `user_data=...`). This remembers a directory chosen in the GUI without modifying the original config or using registry/global preferences.
4. Read `selected-user-data/player-settings.ini`: only GUI-controlled override keys are accepted. A recursive `user_data` key here is rejected.
5. Merge base → saved player overrides → CLI. Explicit CLI profile replaces inherited custom dimensions, not render policy. A higher layer's explicit `render_percent` or `scale` replaces the lower layer's opposite key; both in one layer are an error. Changing other in-game settings does not migrate explicit legacy scale. Explicit `--user-data` ignores the location record and remains authoritative.

A GUI Save serializes only the GUI-controlled override keys, not diagnostic flags or advanced text configuration. Both files are UTF-8 `[launcher]` records, atomically written through a unique `CREATE_NEW` temporary, full write, `FlushFileBuffers`, `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)`. A failed replacement preserves the previous file and removes only the temporary created by that attempt. Existing descendant symlinks/junctions are rejected before reads/writes and rechecked before replacement; canonical drive/UNC roots retain existing Wine/WSL treatment. The settings destination, temporary and location anchor are guarded. Sources and HD trees must not overlap player data or the writable location anchor.

The two individual file commits (preferences, then location) are not a filesystem-wide transaction. If the location commit fails, the GUI reports failure; the old location is intact and the separately committed selected-folder settings may exist. No existing config/card/source is replaced to recover from that error. Preferences are ordinary player-owned plaintext, not a hostile-process filesystem sandbox.

All relative paths remain executable-relative, never caller-cwd-relative. ISO/HD/font/localization sources are read-only. Existing cards remain in their chosen directory. Validation/dry-run do not create directories, preference files, logs or cards.

## Bundled-data contract

- `--game-data DIR`, or `EXE/game-data` autodetection when no explicit ISO, expects **boot.elf** and **disc.at1pak**. An optional manifest is not trusted as authority.
- The actual direct ELF is checked as little-endian MIPS ELF32, bounded to 52 bytes..64 MiB, hashed through the existing CNG SHA-256 path and required to match `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
- Container magic must be **AT1PAK01**. The launcher does not duplicate the runtime's pack-index/content validator. Both source handles stay share-read/read-only through child exit.
- Native argv starts `ArTonelico.exe "DIR/boot.elf" --disc "DIR/disc.at1pak" --window --memcard ... --game-dir ... --no-record`.
- An existing malformed/incomplete selected or autodetected data directory is an error, **not** an excuse to fall back to a different ISO/source. Explicit `--iso PATH` remains an intentional supported source override. With no data directory and no explicit source, existing `EXE/game.iso` behavior remains.
- Plan/validation JSON identifies `source_kind=game-data|iso`; bundled inspection reports `boot_file_bytes`, not a fictitious ISO byte count.

## Build / exporter integration

`tools/build_launcher.py` is the sole launcher producer. It now exposes explicit `SOURCES` and `SOURCE_BINDINGS` inventories and binds all frontend source bytes in `launcher-build.json`.

Required launcher source additions for the parent exporter/source snapshot:

- `native/at1_launcher_frontend.cpp`
- `native/at1_launcher_frontend.hpp`

Changed producer/source paths: `native/port_launcher.cpp`, `tools/build_launcher.py`. No `.rc`/external resources are required. The producer links `bcrypt`, `shell32`, `comdlg32`, `user32`, **gdi32, ole32, uuid**, and targets Windows 10 (`WINVER`/`_WIN32_WINNT=0x0A00`) for per-monitor DPI APIs. It is still a static x64 GUI PE, OS DLL imports only, no delayed imports or compiler runtime DLL dependency. Runtime/game CMake/build/exporter changes remain the parent lane's responsibility.

The exporter binds the complete `SOURCE_BINDINGS`, not only `port_launcher.cpp`, and requires both frontend source files in SOURCE. Defaults INI needs no new keys for correct default behavior; comments now describe the main screen, bundled-data detection and separate FPS/cursor/speed controls. No HD pack is bundled.

## Focused executable verification

Use the existing workspace toolchain/environment; no dependency installs or game build:

```sh
W=/home/xipong/agent-work-main
P=$W/projects/ArTonelicoNative
$W/scripts/agent-storage run --task at-front-build \
  --keep out/launcher/ArTonelicoLauncher.exe --keep out/launcher/launcher-build.json -- \
  $W/scripts/agent-python -B "$P/tools/build_launcher.py"

# L is the retained production EXE from the build receipt.
$W/scripts/agent-storage run --task at-front-tests --keep out/launcher-tests.json -- \
  $W/scripts/agent-python -B "$P/tests/test_port_launcher.py" --launcher "$L" \
  --case test_atomic_player_settings_commit_failure_and_reparse \
  --case test_fps_cursor_and_saved_speed_reach_actual_child \
  --case test_bundled_direct_elf_autodetect_actual_child_no_fallback \
  --case test_player_overlay_location_cli_precedence_and_preservation \
  --case test_player_settings_reparse_and_pak_overlap_guards

$W/scripts/agent-storage run --task at-front-ui \
  --keep out/frontend-smoke.json --keep out/frontend-evidence.zip -- \
  $W/scripts/agent-python -B "$P/tests/test_launcher_frontend.py" --launcher "$L"
```

The native tests compile an explicitly **test-only** source-hash fixture and a Win32 observer child. Production has no runtime hash bypass. Tests inspect real child argv, cwd and environment, not Python copies of the planner. Existing diagnostic assertions were migrated to accept the already-supported `--no-limit` and reject its duplicate instead.

The UI smoke creates an owned non-input Win32 desktop with `CreateDesktopW`. It passes the **real native `STARTUPINFOW.lpDesktop` structure through ctypes `CreateProcessW`**: simply attaching a Python `subprocess.STARTUPINFO.lpDesktop` attribute does not marshal that field on the installed CPython. This matters for isolation; the worker verifies its actual desktop name before creating any window. No `SwitchDesktop`, global input, foreground manipulation or real game launch is used. Messages/captures are scoped to exact owned HWND/PID. `PrintWindow` captures the main/settings windows; the archive retains screenshots plus the source-bound receipt. Disposable fixtures, cards, logs and executables are removed by the storage wrapper. The smoke covers control → explicit Save → reload → plan → child environment, invalid Save, Escape/close cancellation, chosen player directory, preset/custom resolution, RU/Japanese, HD enable/disable, cursor, output cap and separate speedup mode. This proves launcher/frontend contracts, not actual gameplay or presentation-performance acceptance.

## Settled evidence

The following Win32 frontend measurements are historical. Current in-game implementation evidence is listed above; these old results do not establish its acceptance.

The final launcher producer after comment-only INI clarification is `at-v16-final-launcher-586b2801f5344ad1bfd126d449b9b3a3/kept/out/launcher/` under the same logs root. It binds the current config and reproduces the exact same production PE SHA256 `e9721a97bff4523f92dddaef7e0086365399c034bce5ce58acf0ec389048069d`; the unchanged executable checks below are reused. Actual post-fix game-renderer controls are recorded in `docs/native-cursor.md`; full relocated GUI Save/restart/Play is a separate integration gate.

All paths below are relative to `/home/xipong/agent-work-main/logs/agent-runs/`.

- **Production launcher build:** `at-front-build-27f87168d88f4465b0c17dac21620ab6/kept/out/launcher/{ArTonelicoLauncher.exe,launcher-build.json}`. SHA-256 **e9721a97bff4523f92dddaef7e0086365399c034bce5ce58acf0ec389048069d**. x64 GUI PE, static compiler runtime, ordinary OS imports only, no delayed imports. Sources stayed unchanged through the final launcher/native/UI checks.
- **Ten focused native cases PASS:** `at-front-tests-bae08234c49b4179a3acdcae54a4441b/kept/out/launcher-tests.json`. That 11-case invocation reported one additional harness failure: the atomic symlink test accidentally resolved its own link before invoking Win32. Its other ten cases passed, including actual launch JSON `source_kind=game-data`, default/explicit direct ELF/pak, CLI/INI/persistence precedence, hostile-environment cleanup, real synthetic-child consumers and existing diagnostic/ISO/translation regressions.
- **Corrected atomic case PASS, isolated rerun:** `at-front-atomic-731f0666bc884b239643bb9aa8bae80f/kept/out/launcher-tests.json`. It passes the original link spelling to Win32, verifies link refusal, a locked-destination commit failure preserving old bytes, successful commit and temporary cleanup. No previously passing unrelated cases were repeated for this harness-only fix.
- **Final real private-desktop smoke PASS, seven stages:** `at-front-ui-00d0e108fb1442a2a13970b22d619796/kept/out/{frontend-smoke.json,frontend-evidence.zip}`. The exact production EXE was opened without arguments and inspected/cancelled/closed on `AT1FrontendQA-40800`; the same settled source with the compile-time synthetic ELF pin then exercised Save/restart/Play and two actual observer-child launches. First: 1600×900, 3×, fullscreen, RU-opening, HD path, output cap 144, cursor150, normal game speed. Second: Deck preset, Japanese, HD disabled, output unlimited, cursor200, game speedup. Source/config/card sentinels remained unchanged. Input desktop was never switched.
- **Inspected production screenshots:** `at-front-view-5d9b342f6d8740d19bb9c9389cc7997a/kept/out/{frontend-main.png,frontend-settings.png}`. Final 786×609 main and 856×833 settings captures show native readable controls, complete lower source/player/HD fields and Save/Cancel buttons, without clipping at the tested DPI.

No real game, WGPU frame-rate/performance acceptance, Proton/Deck hardware campaign or whole-game build/export was performed in this lane. The parent integration owns those remaining product checks. The frontend lane has no outstanding blocker.

## Parent actual-game integration

This section records the old explicit Win32 frontend route, not the new in-game menu. Any legacy rerun must opt into `--frontend`; do not use this helper as the new menu's acceptance gate.

The extracted **V16.4-dev3 / nativeV16g** production PLAYER was exercised without an ISO or external game-data path. Real GUI Save1600×900/3×/cap30 → exit/restart → reload → ordinary Play launched the actual native game. Native log confirmed actual client1600×900/internal3×; saved settings retained windowed/Japanese/cursorauto/no_limit0. Measured **570EE frames,281successful presents,280intervals/9322.337ms =30.035387outputFPS**, p95interval34.465ms/max53.890ms. EE/interval-window estimate61.143466Hz is not CPU MHz or a new-animation-FPS claim. Intentional cap282 == negativeACK282, not282surface failures. Input desktop was not switched, no global input was used, and the original config was unchanged. The owned game's image-verified HWND was closed after ten seconds of native presentation; normal GUI startup intentionally rejects --frames/--snapshot diagnostics. Inspected native screenshots show complete readable controls and Save/Cancel; very long paths are horizontally clipped in the main summary/edit view.

Evidence: `logs/agent-runs/at-v16g-public-settings-52283451516e465697aca77f365f82c8/kept/out/{remaster-public.json,remaster-public-evidence.zip}` and `builds/ArTonelicoNative/releases/native-remaster-v16.4-dev3/qa/{actual-main.png,actual-settings.png}`. NativeSHA15fb603770979e6ae88d0251e0c28dfbb80354eceaca9889e85bda574664a9be; exact launcherSHAe9721a97bff4523f92dddaef7e0086365399c034bce5ce58acf0ec389048069d. Independent THIS PLAYER JP600/594presents andRU1200/1177 boots exited0 with bundled source insidePLAYER. Earlier567/280/30.0519FPS receipt remains historical at `at-v16-public-settings-ade653a2932d4a62aa4e3d6cbd2c2fae`, not the current measurement.

Repeat the actual, non-fixture GUI→game check with native Windows Python and a fresh owned output directory:

```powershell
python tools/windows_frontend_game_probe.py --root 'C:\owned PLAYER' --output 'C:\owned QA output'
```

This developer tool needs the SOURCE tree (including its existing Win32 helper), not Python on the player's machine. It creates new player data exclusively and refuses an input-desktop worker. It does not certify all campaign stages or all physical monitor modes.
