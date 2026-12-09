# Display backend owners

`../gpu.hpp` remains the runtime-facing API. Each `.cpp` below is compiled as a
separate translation unit; the private headers are shared contracts for these
owners and the native white-box fixtures.

| Owner | Responsibility |
| --- | --- |
| `device.cpp` | Device startup, error callbacks, allocation bounds and explicit shutdown. |
| `state.cpp` | GPU resource storage, in the original construction/destruction order. |
| `source.cpp` | Source draw batching, material/raster setup, HD selection and recording. |
| `hud.cpp` | Source-owned HUD and caption admission into the window compositor. |
| `images.cpp` | Immutable native image/palette publication and texture leases. |
| `publication.cpp` | Preparing and publishing a sealed source picture. |
| `submission.cpp` | Ordered source submission, bounded queue credits, the post worker and timing. |
| `surface.cpp` | Surface configuration, format programs, recovery and drawable limits. |
| `window_ui.cpp` | Retained window payloads, atlas uploads, damage and overlay composition. |
| `presentation.cpp` | Visual sampling, presentation receipts and display scheduling. |
| `capture.cpp` | Native surface readback and color/depth capture. |

`state.hpp` describes the shared resource and scheduling state. `source.hpp`,
`window_ui.hpp`, `presentation.hpp`, `surface.hpp` and `capture.hpp` expose only
the additional contracts used across their owner boundary or by white-box
fixtures. None is a new public runtime API.

The source FIFO, post worker and visual owner retain their existing handoff
order. Device resources are defined together in `state.cpp`; adjacent owners
keep only their CPU caches and counters. Explicit shutdown still drains the
post worker before clearing retained readers and releasing the device. Window
payload pooling and outline-atlas ownership stay with their existing owners.

Window admission encodes modal canvases once. The HUD composition owner appends
encoded image records and immutable atlas blocks directly; retained layers use
that same packet format. A failed stage leaves the accepted candidate intact.

Fixtures include `tests/native_display_fixture.hpp` and link these same
production translation units. They do not embed a second display backend.
