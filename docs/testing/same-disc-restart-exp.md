# Optional QA experiment: same-disc restart after Game Over

This is a local, read-only evidence check, not a launcher or a runtime fix.
Use only an authorized installation, disposable QA card copies, and a
diagnostic PLAYER you built or independently verified. The checker never
runs a program, writes a card, or uses a guest value as a host path.

## Reproduce and check the receipt

1. Reproduce a normal defeat in the approved diagnostic build. Capture a
   frame after the Game Over label appears and a frame as it fades. Let the
   old process exit. Add `--trace-syscalls` to that run and set
   `PS2_TRACE_SYS='6 7'` and `PS2_PEEK=40,20`. Keep its log and actual exit
   status. Do not post the log, captures, or card.
2. Check the scoped trace against the pinned Japanese retail boot image,
   and verify the diagnostic binary:

   ```sh
   python3 tests/runtime/same_disc_restart_receipt.py check \
       --install "$INSTALL" --player "$PLAYER" --log "$DEFEAT_LOG" \
       --status "$DEFEAT_EXIT_STATUS"
   ```

   The default PLAYER digest is the exact build used in the experiment.
   For another independently audited diagnostic build supply its known
   expected digest with `--player-sha256`. Do not derive trust from an
   untrusted log. This check is deliberately scoped to the witnessed
   retail caller and scratch argv layout, not a generic PS2 exec handler.
   It requires one clean n6 request from that caller, no guest arguments,
   the canonical same-disc NUL-terminated filename, and matching terminal
   receipts. A passing check authorizes no process launch.

## Optional cold-start control

Once the former process has fully exited, make a new ordinary cold launch
of the same trusted PLAYER with the same verified install and the same
owned QA card. For an independent control, make another cold launch using a
byte-identical copy of the pre-test card. Choose fresh user-data directories
and matching stock language/render settings. Neither launch should inherit
a load-state path, queued inputs, skip-title option, capture settings,
syscall/peek tracing, or frame limit from the defeat replay. For capture
experiments set independent, identical observer markers and limits in the
two new runs. Either let both original openings finish, or use the same
ordinary Start input in both. At the title use ordinary Confirm and Down
to verify that the real menu responds, not just that the logo appears.
There is no need to select New Game or write a save.

```sh
python3 tests/runtime/same_disc_restart_receipt.py compare \
    --post "$POST_FRAMES" --cold "$CONTROL_FRAMES" --frames 650 700 753 \
    --cards "$CARD_BEFORE_COPY" "$POST_CARD_COPY" "$CONTROL_CARD_COPY"
python3 tests/runtime/same_disc_restart_receipt.py selftest
```

Example frame numbers are for the original matched route; use the actual
markers from your fresh runs. Visual inspection is still needed to identify
the title/menu, and settings should be checked against their prior bytes.

### Observed result and limits

On Linux headless software Vulkan, 4:3 at 100% with stock JP: Game Over
rendered and faded; the old process terminated on the same-disc request.
The experimental fresh launch showed the title. The neutral cold comparison
was pixel-identical at 8/8 markers. A separate input comparison was
pixel-identical at 7/7 markers, including normal menu navigation
from Load Game to System. The QA cards, saved checkpoints, and settings
were unchanged. The offline check passes one synthetic positive and 15
negative cases, including other callers or filenames, ExecPS2, nonzero
argc, crash, external kill, native desktop quit, window close, and duplicate
or truncated receipts. The quit cases are **receipt-level** tests, not live
window testing. No Windows, hardware GPU, Hor+ or full RU runtime checks
were performed.

## Product boundary (not implemented)

Have the authenticated EE binding report a typed terminal disposition
such as **restart this verified title**, distinct from clean quit or error.
Only the ordinary interactive host may consume it, once, after the old
session has drained presentation, joined its workers and successfully
flushed the card and quick-save files. Native desktop/window quit takes
precedence. Invalid target, other caller, diagnostic run, unclean shutdown
or failed save must not restart; no guest pathname or argv crosses the
host boundary.

Keep the window, user settings and the OS input/surface owner in the host.
A separate per-title owner can tear down the old EE/IOP, audio, resource
leases and input/presentation receipts while the host displays a transition.
Re-enter through the same authenticated cold boot, with a new generation,
fresh session-owned Vulkan/swapchain resources and no old input, clock or
callbacks. Sync fences and rebind the drawable before showing the title.
Do not bypass the current warm-load refusal for text, labels and
widescreen. The Linux harness proved the cold bootstrap, not persistence of
the window or any in-process reset. Verify the latter with ordinary quit,
load, focus, localized and wide flows before promoting it.
