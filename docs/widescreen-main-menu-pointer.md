# Source-bound widescreen main-menu pointer

With the nine main-menu panel records aligned to their text (see
`widescreen-main-menu.md`), the existing native menu pointer bridge can use the
same affine as rendering. No new guest selector, synthetic return value or
full-window confirmation is introduced.

Pointer events are already normalized by the host to the actual fitted content
viewport, 0..65536. A 640-wide UI transformed by `x' = 80 + 0.75*x` therefore
occupies normalized left=8192 and width=49152. Capture stores that viewport in
the immutable submitted menu snapshot. The semantic bridge's existing inverse
mapping then recovers native coordinates before its existing half-open row test.
Y remains unchanged. QHD/4K window sizes do not enter this second mapping.

Only the exact main-menu lifetime/layout is enabled: native birth/resume,
post-draw snapshot, matching successful render ACK, live source layout, exact
selector caller/stack, fresh frame and matching viewport revision are still
required. Each immutable submission also carries the actual queued GS aspect
compatibility. A successful movie/mixed/fallback 4:3 present cannot authenticate
pointer coordinates normalized for requested 16:9. Independent main/recipe/battle
source keyboard leases remain available; pointer arms, pending pulses and queues
are cleared. Focus/aspect/resize changes revoke ownership and need another ACK.
Original confirmation still runs through the generated native selector and its
action-ID mapping. Other wide game surfaces are not admitted by this change.

`tests/test_desktop_pointer_coordinator.py` exercises real transformed AOT
selector slices and the host transport/coordinator. Its wide cases check no
inherited ACK, rejection of the old uncompressed column and points outside the
half-open compressed row, original ID14 confirmation from the compressed
column, duplicate prevention, focus invalidation and native close.

Validated with Clang 19. `tests/test_pointer_aspect_gate.py` also checks 20
request/enable/queued-aspect combinations with GCC ASan/UBSan and production
GS-to-coordinator wiring. The separate renderer affine test passes GCC
ASan/UBSan; the AOT fixture was not sanitizer-tested because this workspace's
Clang runtime libraries are unavailable. This is a CPU integration test, not a
live QHD/4K screenshot, Steam Deck input test or all-menus certification.
