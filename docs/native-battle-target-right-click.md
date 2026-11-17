# Right-click cancellation of the native battle target selector

The existing source-owned normal, single living enemy target selector now accepts a right click to cancel. This is deliberately narrower than a general battle back button: command rings, group/self/dead/special target modes and wide battle pointer geometry remain outside this route.

An immutable, successfully ACKed target image is required. The original actor/turn generation, target IDs and actors, horizontal list, selected indices, source frame, focus, viewport and short event lifetime are revalidated. The staged request is bound to the `1e2704` selector entry and the actual evaluator stack, including saved `1cf874` and `1d12d8` continuations. Native keyboard/gamepad input wins before distinguishing confirm and cancel reads, preventing a native confirm from leaving a deferred mouse cancel behind.

The new optional callback wraps only the original `1e2730` cancel operand. It supplies one local `0x4000` operand to the existing selector, not a global pad write, target focus setter or fabricated return value. The original selector produces result 2, and the original `1d14bc` consumer follows its cancellation branch to return 1 and retire the source target owner. The existing confirmation path remains separate. Null callbacks preserve CPU/register/budget behavior.

`tests/test_battle_target_cancel.py` reuses the complete pinned source-unit extraction of the battle coordinator fixture. It runs the actual selector and consumer for both target indices, checks that the entire battle allocation is unchanged, and rejects any call to the target-commit boundary. It also covers post-staging focus, viewport, age, turn, selection, list and actor invalidations; native-confirm/neutral no replay; same-ACK reuse; command/wide rejection; and default-inert callbacks. Sound and visual cleanup remain explicit test boundaries. The ACK target geometry in this fixture is the established post-projection packet fixture, not a new live renderer capture.

Example (private retail files are required and are never committed):

```sh
AGENT_OUT_DIR=/tmp AT1_PRIVATE_ROOT=/path/to/private \
CXX='g++ -mavx2' AT1_SYSTEM_MENU_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
PYTHONPATH=tools python -m pytest -q tests/test_battle_target_cancel.py
```

This is CPU/source and transport evidence, not a Windows build, live battle, GPU visual acceptance, attack-effect test or a claim that all battle mouse interactions are complete. No retail assets, player saves or generated game code are published.
