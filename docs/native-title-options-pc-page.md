# PC settings from Title Options

The title Options action uses the same original System wrapper as the in-game
menu, but returns to `2D3D4C` rather than the in-game dispatcher. Treating those
as one caller had left the title entry without the added PC settings page.

The additional origin is explicit in PageBinding and is enabled only after
checking the retail title wrapper/frame and exact call instructions against
the pinned executable. At reservation, the title object must be entry SP+80:
48 bytes of framework and 32 bytes of update callback. Saved returns are
entry SP+16=`13CD18`, object-16=`2D3E60`, object+2448=`14377C`.
All lifecycle/stage descriptors, current and initialized phase 3, depth 1,
self pointer, dynamic 2–4-row ordered action map, enabled cells and selected
last-row action 3 must match. An arbitrary invocation of the System wrapper
with a title-looking return address does not reserve the page.

The admitted caller is recorded in the extension header. Every existing
page operation and the release path checks it against the original wrapper's
saved return. Title-origin headers also recheck the unchanged parent source
chain. In-game callers keep their original check. Both paths use the same
original System initializer, selector, PC child navigation, cancellation and
cleanup, with no substituted game action or save loader.

The focused actual-AOT fixture covers full in-game and title-origin System
lifecycles, bounded-budget child entry/return, original stack restoration,
and atomic refusals for malformed title parent state. Title dispatch itself
and a visual GPU playthrough are not executed. No game assets or saves are
published or changed; settings tests use their temporary test files.
