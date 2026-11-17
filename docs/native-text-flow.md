# Native text flow boundary

`at1::text_flow::plan` accepts immutable encoded text, contiguous measured token
spans and a fixed-point line width. It produces an owned byte stream, native
line count and glyph offsets/advances. It has no CPU, guest-memory, font or
renderer dependency. A failed plan leaves the caller's result unchanged.

The existing story and copied-UI consumer in `at1_text_overlay.cpp` now uses this
boundary. Its source adapter still authenticates geometry and image descriptors,
decodes the game control grammar and obtains font metrics. Guest heap allocation,
source lifetimes, typewriter timing and draw publication remain with their
existing owners. Extensions can build measured tokens without inheriting those
hardware dependencies; passing the planner does not authorize guest writes.

The planner retains every input byte and inserts only whole `CR` control tokens.
It enforces 20 lines, 255 ordinary operations, 254 columns per line and 4096 bytes
including the terminator. Pixel width and column counts are separate constraints.
The actual consumer additionally checks its native height and reparses the final
stream before publishing it.

`tests/test_native_text_flow.py` checks exact word/control order, metric offsets,
atomic refusal and the real dialogue adapter using controlled RAM and metrics.
It does not claim a game playthrough or GPU/font visual acceptance.
