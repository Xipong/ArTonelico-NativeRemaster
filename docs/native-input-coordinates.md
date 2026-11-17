# Native client-coordinate mapping

`native_input_coordinates.hpp` separates client-viewport mapping from SDL event
handling. The value helper uses only standard integer types. It does not choose
an aspect ratio, create a viewport, inspect devices, read guest state or send an
input action.

The existing SDL `State::viewport` still obtains the window size and calls the
same `native_video::fit`. It passes that rectangle to the helper. Half-open hit
bounds, 0..65535 normalized coordinates, integer floor, and unchanged outputs on
refusal are preserved. SDL logical-to-window event conversion, focus, drag,
keyboard/controller arbitration and render policy are untouched.

Difference/subtraction arithmetic is evaluated in 64 bits. This is equal to the
old calculation for every rectangle returned by the original fit, while making
invalid/extreme synthetic rectangles safe rather than relying on signed overflow.
Non-positive dimensions and points outside the viewport are refused. This adds
no reachable input mode to the existing SDL caller.

A differential ASan/UBSan fixture checks the original mapping across 216,562
cases: both existing aspect modes, zero/negative/extreme client dimensions,
boundaries and deterministic random windows. The unchanged SDL drag fixture
executes the actual host event path using SDL's dummy window driver, including
release, duplicate events, foreign windows, outside movement and focus loss.
Neither test launches the game or validates visual output.

The Win32 input receipt binds the adjacent coordinate header only when its
selected desktop_input header includes it. The real receipt function is tested
with current and historical source trees, retaining the protocol dependency and
rejecting a missing coordinate header before compiler execution. Compiler and
executable calls are explicit mocks in that metadata test; it is not Windows
execution evidence. Runtime source-tree packaging already includes tracked host
headers; this is not a canonical adapter receipt or a new staged native module.
