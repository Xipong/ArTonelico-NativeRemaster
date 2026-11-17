# Native battle target navigation with the mouse wheel

The wheel now cycles the existing normal single-living-enemy target selector. It follows the original horizontal target ordering and original wraparound behavior rather than screen position, actor-slot order or a host-maintained selection. Group, self, dead and special targeting, command-ring wheels and wide battle pointer geometry remain unsupported by this route.

The host stages one direction against an immutable ACKed target image and the source-owned actor/turn generation. It rechecks the exact lists, selected indices, nested source stack, focus, viewport and event lifetime. Two optional default-inert callbacks wrap only the original directional operands at `1e2754` and `1e27d4`. The original `1e2704` selector then performs its normal selection/wrap logic and calls the original `1e268c` setter. Result 4 follows the original target evaluator's refresh branch and returns -1, keeping the same targeting stage. No host setter, global pad write, confirm pulse or target-commit operation is involved.

A down request survives the preceding up read but is consumed once at its matching original operand. Native keyboard/gamepad input takes precedence before read-kind matching. After navigation, pointer images and queued clicks are retired until a new ACK; the authenticated keyboard lease is preserved. A click queued behind a wheel therefore cannot confirm a different target, and a new ACK can admit another wheel without inventing a new actor-turn generation.

`tests/test_battle_target_wheel.py` runs the pinned original selector, setter and evaluator for every initial position in 2- and 8-target lists, both directions, wraparound and reverse movement. It also covers a one-target list, outside coordinates, failed ACK, wide/command rejection, post-staging identity/focus/viewport/age changes, native-confirm priority, no replay, default-inert callbacks and keyboard-lease preservation. Target commit is an explicit failure boundary. Sound and visual refresh helpers remain mocked boundaries; the selection/wrap/setter and evaluator return are actual source. The existing post-projection target packet fixture supplies ACK geometry, not a new live-renderer capture.

Run with private retail source and no player saves:

```sh
AGENT_OUT_DIR=/tmp AT1_PRIVATE_ROOT=/path/to/private \
CXX='g++ -mavx2' AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
PYTHONPATH=tools python -m pytest -q tests/test_battle_target_wheel.py
```

The cancellation and existing full Attack/target click tests remain regressions. This is CPU/source/transport evidence, not a packaged build, live-game or GPU visual acceptance claim. No retail assets or generated game code are committed.
