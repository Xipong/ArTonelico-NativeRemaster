# SDL event decoding boundary

`host/sdl_input_events.hpp` owns the existing SDL event/window classification,
mouse-button ID mapping, event-attached cursor coordinate decoding and saturated
wheel direction. `desktop_input::State` calls the same inline functions through
its new include. All five function bodies are moved verbatim, preserving names,
types and conditional SDL-version behavior.

This is a backend adapter, not a native action model. It depends only on SDL and
existing keymap IDs, and can compile independently of PointerBridge, native_video,
source/game headers and State. Input ownership, focus, suppression, dialogue
revocation, viewport fitting, routing and sampling stay in State unchanged.
No new fallback, binding, gameplay action or lifetime policy is introduced.

Tests keep a frozen pre-extraction oracle, compare all 256 mouse button IDs,
extreme wheel values and 2,268 actual SDL position cases across foreign/null
windows, no renderer, renderer without logical sizing and two logical sizes.
The isolated compiler receives only the adapter and keymap headers plus SDL.
Existing complete-host action/SDL/keyboard/lifecycle tests protect integration.

The Win32 receipt includes the adapter conditionally for selected current host
sources. Existing current/legacy receipt and real disposable Git source producer
and SOURCE collector tests cover the new header, including missing/drift failures.
They do not establish a Windows executable build, full release ZIP or gameplay.
