# Native UI text

`../../at1_ui_text.hpp` is the public interface; `../../at1_ui_text.cpp`
routes the instrumented EE events to these owners.

| File | Responsibility |
| --- | --- |
| `catalog.cpp` | Authenticate the retail catalogue, validate tokens and original glyphs, configure the immutable package. |
| `help_art.hpp` | Bind stock IPU Help resources by decoded RGB and paint title ink before packing. |
| `source.cpp` | Authenticate live source bytes and objects, publish guest pointers, track external generations and prompt identity. |
| `composed.cpp` | Capture and retire recipe, crafting, pickup and reward strings at their original producer boundaries. |
| `flow.cpp` | Fit Help and description layouts, maintain scoped metrics, and size/restore captions. |
| `labels.cpp` | Load label edits, prepare speaker/menu ink and authenticate native label consumers. |
| `font.cpp` | Prepare bundled/selected font providers and preserve the Windows outline branch. |
| `dialogue.cpp` | Bind copied dialogue, admit the AOT glyph journal and submit retained logical ink. |
| `state.cpp` | Define the shared source state, counters, font providers and thread-local caches in their original lifetime order. |

The two private headers describe the source/layout state and the label/ink
state. They are implementation details, shared with the CPU fixtures through a
test-only header. Every `.cpp` is compiled independently in both production and
the direct fixture builders.
