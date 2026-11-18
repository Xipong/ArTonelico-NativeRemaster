# PC settings output page: integration and QA

The public route is retail System → PC settings, including the separately
admitted Title → Options origin. The first authenticated child list record
skips the complete guest PC list; the retail parent page, background and shell
remain in the game image. `window.cpp` offers a copied frame/viewport-bound page
through the existing post-blit overlay (or native SDL output). The original EE
selector/host transaction is authoritative; the host painter owns no input and
writes no INI. The established presentation ACK still gates the pointer ticket.

The Windows host uses the exact private bundled M PLUS Rounded 1c Medium and
PT Serif Caption faces. Non-Windows native executables and missing bundled
fonts keep the guest fallback. The public Windows build needs the existing font
files beside the executable under `assets/fonts`; no global registration.

## Combined build / one bounded capture

1. Build the combined Windows runtime with the existing retail System/UI AOT
   hooks (`tools/build_windows.py`, native SDL2/WGPU configuration); retain the
   existing `draw_native_list` edge. Bind both new `host/pc_settings_page*.hpp`
   files, `host/window.cpp`, and the three byte-identical System/model mirrors
   to the new reviewed runtime source identity. No new translation unit,
   native API, GPU edit, CMake dependency or font package is needed.
2. Put the resulting runner, its runtime DLLs and the existing `assets/fonts`
   directory in an owned QA copy; use the matching read-only component data.
   Do not point it at normal user data, save files or an installed PLAYER.
3. Use `tools/probe_native.py --native-window --paced --resolution 2560x1440
   --render-percent 100 --present-at FRAME --frames END --timeout SECONDS`
   with the combined `--runner`, matching `--elf`/`--disc`, and the previously
   validated route's `--press` sequence. This uses a private non-input Windows
   desktop and a fresh isolated card. Use only navigation/Back; do not Keep,
   save, load, or send foreground input. For the existing in-game System tape,
   `docs/qhd-system-settings.md` identifies 11760 (PC child), 11824 (focus
   advanced) and 12141 (end). For Title, use that build's validated Title →
   Options tape and check the Options breadcrumb. No `--widescreen` for 4:3.
4. Inspect the exact post-overlay PPM, not the final GS/source readback. The
   comment must report drawable 2560×1440, viewport `320,0,1920,1440`. In the
   main PC tab the panel rectangle is `912,139,1260,1173`; there should be one
   set of settings rows and no old child chrome. Confirm the retail page after
   Back, no F1 debug page, and no new save/card changes. An exact frame can be
   capped out; use the frame-bound route (`PS2_ONE_THREAD=1`, diagnostic
   present cap unset/unlimited) if the scheduled run supersedes the frame.

`pc_settings_page_win32.cpp` is a headless visual witness, not an alternate
UI. Compile it with C++20, `-municode -lgdi32`, and the runtime `host` and
`runtime/include` paths. Run it with the bundled `assets/fonts` path and an
owned output PPM path. It exercises the production painter/Windows font code
and all four page sections, EN/RU and transaction states. Its retained classic
QHD panel has a neutral backdrop (not a game screenshot).
