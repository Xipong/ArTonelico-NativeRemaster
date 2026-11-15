# Native cursor / presentation boundary

## Frozen host implementation

- Original `assets/cursors/at1-crystal.svg`, all three RGBA assets and preview are unchanged. No simplified/redrawn artwork was applied. The user identified the small size as the issue; an actual second OS cursor overlay was not established.
- `PS2_CURSOR_SCALE=auto|100|150|200` is validated before SDL initialization. Default `auto`: base 48 px for logical client height <=900; base 32 otherwise (including >=1080). Manual values scale base 32, independent of client size. Multiply by effective DPI/96, then choose nearest original 32/48/64 asset (ties upward); clamp at 64. No new assets are needed for this bounded policy.
- Windows uses `GetDpiForWindow`, not physical monitor density, and converts SDL2 Win32 client pixels to logical DIPs before the low-resolution rule. Resize/display/DPI changes are reevaluated during polling. Hotspot remains original `(3,3)/48`, rounded to `(2,2)`, `(3,3)`, `(4,4)`.
- Cursor intent is separate from accepted game actions/prompt device. Owned SDL motion with nonzero relative displacement, mouse button edges or wheel show it, even for unsupported in-game clicks. Keyboard-only startup/confirm do not. Meaningful port-0 pad activity hides it; axis hysteresis rejects idle drift and held-stick re-selection. Keyboard after mouse leaves it visible. No idle timer, to avoid disrupting mixed keyboard+mouse play. Focus loss/leave clears intent; outside/unfocused window restores visible SDL default. Relative stick mode stays hidden. No warp/system-cursor/settings operation.
- `PS2_PRESENT_FPS`: default 60, decimal 0..2147483647, 0 unlimited presentation. The parent expanded the bounded parser to the frontend's complete int32 domain with checked multiplication; 1001 and INT32_MAX are admitted, INT32_MAX+1 is refused. Includes GUI rates 30/60/90/120/144/165/240. `PS2_NO_LIMIT` remains the separate original unpaced game-execution switch. `pace()`, `no_limit()`, `audio_paced()` and `wait_until()` are byte-identical to runtime Git HEAD.
- `host/presentation.hpp` is the shared thread-safe presentation gate/completion counter. It never sleeps or touches EE/SPU pacing. Deadlines preserve normal source jitter; a missed full period is discarded instead of accumulating unbounded catch-up debt. A high cap cannot manufacture frames or interpolate animation.
- SDL paths gate at native `SDL_RenderPresent`. Skipped frames receive false native-pointer ACKs; menu redraw stays dirty for retry, with no game-frame ACK. Hidden/invalid displays never ACK true. SDL2 returns void: counter means completed native present calls, not independently observed compositor scanout.
- SDL fallback forces exact-current synchronous display transfer: its old async readback can return older pixels without their frame token. `show_pixels` refuses positive pointer ACK for unidentified async transfers. The queued `picture_frame()` token is used, never latest `frames_run()`. Source queue processing/retirement remains in the unchanged GS loop.
- Header: EE/vblank Hz separately from completed presentation FPS; successful-present interval mean and recent-240 p95/max; process CPU in occupied cores; renderer GPU-time estimate in ms/s, **not hardware utilization**. External GS presentation is explicitly `n/a`. Counters are in memory; no new per-frame disk logging.

## Current V16.3 cursor evidence

`tools/probe_native_cursor.py` and `tests/native_cursor_resource_win32.cpp`
bind the cursor header to the frozen V16.3 SOURCE, the SDL DLL to PLAYER, and
compare the original SVG plus all three RGBA files byte-for-byte with V15.
The three delivered PLAYER RGBA files also match. No artwork redesign or
second software cursor layer is used: the host selects one SDL cursor with
`SDL_SetCursor`, rather than painting another pointer over the native frame.

Fresh native Windows resource readback at **96 DPI**:

| Actual SDL client | Actual Win32 HCURSOR bitmap | Hotspot |
|---|---|---|
| 640×480 | 48×48 | 3,3 |
| 960×540 | 48×48 | 3,3 |
| 1280×800 | 48×48 | 3,3 |
| 1600×900 | 48×48 | 3,3 |
| 1920×1080 | 32×32 | 2,2 |

These are `GetIconInfo` results for the resource selected by the production
`Cursor` class, not only policy-function assertions. Native `DrawIconEx`
readback on dark and light backgrounds matches the original RGBA artwork
within **1/255 per channel** (alpha rounding). Keyboard startup hides the
custom cursor, an SDL mouse event shows it, pad input hides it, and leaving
ownership restores the default cursor. A counterfactual old32px policy in
an owned header overlay is rejected by the real native window test; no
production header is mutated.

The diagnostic reads a private SDL cursor layout only after checking exact
SDL **2.32.10**, independently binding the DLL to the shipped PLAYER. Vendor
sources `src/events/SDL_mouse_c.h` and `src/video/windows/SDL_windowsmouse.c`
from `libsdl-org/SDL` release2.32.10 establish that layout and HCURSOR field.
This is test-only introspection; production uses the public SDL API.

Evidence: `logs/agent-runs/at-cursor-native-proof-fixed-8c00c30bc4854a0c94d45ac4bd31bc08/kept/out/`.
The first harness compile failed for a missing runtime include path; the
runner was repaired and the original failure receipt retained separately.
The contact sheet is actual native resource pixels at1× and4× nearest zoom.
It is **not** a physical cursor screenshot in the user's game window:
ownership is controlled by the fixture on a private non-input desktop.
Actual game-focus/mouse-attack acceptance remains separate.

## GPU/system integration

- Actual target ownership is `run_window → attach_gpu → ps2::attach_window → gs::attach_window → private init_for_window → gpu::init`. A surface is created before adapter selection, passed as `compatibleSurface`, and checked for nonempty formats/present modes plus RenderAttachment usage before device/shader work. Compatible Vulkan stays first; target-incompatible default startup can try DX12. Explicit API requests refuse another API or SDL. Headless/lazy init retains its public API, external GS validates before opening, and forced SDL/WMInfo failure still initialize GS once.
- The prepared surface is reused only for the same native target; dimensions may change during shader startup. Failed startup attempts release surface/adapter/device/instance. No OS driver/display setting changes.
- Native cap admission is **before surface acquisition**, after draining the prior async owner. A capped source still advances compute/field work, submits GPU commands and receives one exact negative pointer ACK; `present()` returns handled, not shown. An acquired image proceeds to Present with no second cap veto, in both synchronous and async submit paths. Menu redraw follows the same pre-acquire rule and has no game-frame ACK.
- `acknowledge_present` counts completed actual native presents, never `Rendered::presented`/handled-work booleans. Acquires/views/API failures do not gain true ACKs; cleanup and exact queued identity remain at their existing owner. Negative SDL readback retirement remains unchanged. External PCSX2 presentation is outside this native cap contract.

### Hardware failure that invalidated the earlier placement

V16 DX12/FHD4×/normal game clock: cap30 completed600EE frames in298.60s game/audio wall time, p95=1009.668ms; cap0 completed the same600frames in10.29s, p95=17.329ms. The old after-acquire veto released an image without Present and stalled subsequent DX12 acquisitions. Exit0 meant execution completed, not smoothness acceptance. Earlier fake-C-API checks counted Present/ACK but did not model an outstanding image. The replacement tests model that lifecycle and detect a reintroduced late veto. Exact measured controls/evidence are in `MODLOG.md`. This newly introduced limiter defect is not attributed to the user's earlier V15 animation stalls.

The corrected native V16a runtime is built. Actual post-fix WebGPU/DX12 FHD1920×1080/internal4×/cap30/normal clock:600EE frames, exit0/no AOT misses;296successful presents,295intervals/9857.263ms,p95=33.938ms,max=34.632ms. Game/audio wall time10.27s instead of298.60s. The default selection automatically rejected target-incompatible Vulkan and selected real DX12, without SDL. Native SHA256 `969c2e0619ba16c035dcd49292375b4c2681ba21e6b82dbe034b04fa6a379a3a`; evidence `logs/agent-runs/at-v16a-cap30-native-d0da843cb0ad44fda3a6a122588668ed/kept/out/`. Cold shader startup~23s is separate from game-time pacing. No quality, effect, resolution or game-clock workaround was used. Relocated public GUI/game acceptance remains the next gate.

## Focused acceptance (NO GAME)

Command:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-cursor-present \
  --keep out/pc-input-receipt.json --keep out/host-presentation.json --keep out/aot-result.txt -- \
  /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/run_pc_input_prompts.py
```

Final receipt:
`/home/xipong/agent-work-main/logs/agent-runs/at1-cursor-present-3a426a3c9b614a18a1cfa6ac266867c9/kept/out/pc-input-receipt.json`

- **65 passed** native Win32/SDL input/cursor checks on a private non-input desktop, original RGBA consumed by actual `SDL_CreateColorCursor`, SDL queue activity, selection/visibility and unchanged click coordinates. These do not establish physical on-screen cursor appearance: `GetCursor()` on a non-input desktop observes the fallback desktop arrow, not this fixture's SDL color resource. No `SwitchDesktop`, physical cursor warp or game launch.
- **39 passed** presentation/counter checks. Production window functions are extracted byte-preserving into a generated native C++ fixture, not replaced by test implementations. COFF otherwise resolves the entire unexecuted game runtime before GC. Actual SDL renderer, texture upload, native present and real title refresh run. Only source identity/ACK and GPU-time producers are fixtures. Boundary slice SHA256: `e60dbf2ed30b71c1ff1ec9b773421a839a470830072354a5d38112a9716c8a35`.
- Measured 30 cap: **122 source requests, 8 completed SDL present calls, 114 capped requests in 0.240638 s**. Each source ACK retired exactly once; true ACK count equals native present count. Unlimited, menu retry, hidden display, unidentified async readback refusal, cap/parser/rate semantics, completion failure, independent EE count, concurrent snapshot and interval statistics passed.
- Both Windows `window.cpp` syntax variants (with/without `PS2_GPU`) passed `-Wall -Wextra -Werror`.
- **2 AOT UI tests passed**, including actual original prompt/menu consequence slices. Not full GS/game visual or performance acceptance.
- Original SVG/RGBA/preview hashes were bound and unchanged across acceptance. Game, ISO/HD, user cards/configs, frozen releases, full native build and exporter were not launched/modified here.

Lane-handoff host SHA256 (before parent diagnostics/parser integration):

```text
aa3f0382e1ccd432b9ed232f640464279a3b28d382535ace6eb9c0d6af64cc57  host/window.cpp
62d9fd05b459afc8ecfb033d00452fe3b6dce25d2cecbd02ca5797da7e116c36  host/at1_cursor.hpp
5adc2328b0dea724427a904c946035519b6d637f0bf7ccf44ffdbdbe59caafa2  host/presentation.hpp
```

Parent integration checks: `tests/test_gpu_present_ack.py` passed three cases/three subtests through original synchronous and both asynchronous C-API completion scopes, including exact negative ACK on cap, successful-present-only counters, menu retry and mutation controls for lost token/bypassed cap. GPU C API is controlled by the fixture; this is not hardware presentation acceptance. The follow-up `run_pc_input_prompts.py --presentation-only` passed41 actual Win32/SDL checks plus both complete window syntax variants. In0.241953s it observed121 requests,8 successful SDL presents and113 capped requests. Unchanged65 cursor checks and two AOT checks were reused, not rerun.

Final native compilation, combined runtime/export binding and actual WebGPU game QA remain the parent integration run. Attachment refusal now prints its SDL/target/capabilities stage rather than silently hiding a fallback in a performance profile.
