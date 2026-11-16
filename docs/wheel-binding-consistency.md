# Wheel rebinding uses the same direction as gameplay

The host Keys page captured raw `SDL_MouseWheelEvent.y`, while gameplay already
normalised `SDL_MOUSEWHEEL_FLIPPED`. On flipped-scroll devices, recording a wheel
gesture therefore bound the opposite direction from the gesture the game later
consumed. The Keys capture path now uses the same semantic direction helper.

Existing custom files are not silently rewritten: a player can rebind a wheel
gesture to replace a previously reversed assignment. Zero/horizontal-only wheel
events still leave capture waiting, and all normal keyboard/button capture,
reserved-key handling, conflict resolution and cancellation paths are unchanged.

`tests/test_wheel_binding_consumer.py` extracts the actual `capture_event` body
from window.cpp, rather than implementing a second capture policy. Only menu
presentation/file-write sinks are controlled. Four combinations of direction
and SDL normal/flipped convention pass through production `assign_input`,
keys-file serialization, parsing, SDL `State` and PS2 button-mask production.
The recorded gesture produces Circle/confirm, while its opposite does not.
The test uses a real SDL dummy window, not a launched game or physical device.
