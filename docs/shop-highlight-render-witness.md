# Completed Shop highlight render witness

This is a prerequisite for source-bound widescreen pointer integration. It does
not enable mouse input or replace the coordinator's presentation acknowledgment,
layout/overlap, lifetime, viewport or current-state checks.

At the proven Shop list draw, begin_shop_capture(owner) starts a bounded capture
of the current frame epoch. The existing source-scoped type11 highlight render
path records the two emitted, already-transformed XYZ endpoints for each of
nine atlas parts. Coordinates are not synthesized by a host event. Storage is
nine endpoint pairs and fixed scalar state, with no allocation.

At original11715c completion, consume_shop_row(descriptor,x,y,width,height)
requires the matching source descriptor and exact271×44 fixed-point geometry.
All nine cap/fill rectangles must have exactly two endpoints in expected order.
Missing parts, duplicated producers, mixed rows or owners, mismatched geometry,
overflow, movie or old frames fail closed. Failure is sticky until a fresh
capture. Each row is consumed once. consume_shop_draw(owner,selected_row)
requires exactly the selected highlight and consumes the draw witness once.

The producer's actual X/Y endpoints are checked against the existing affine.
No new scaling, font, atlas, UV/color or input behavior is introduced. Frame
begin clears capture; frame finish cannot leave a usable active witness.

The isolated source fixture runs the original nine-patch producers for every
one of the five rows, buy and sell, plus duplicate/interleaved rows, absent
centre part, wrong owner/caller, malformed bounds, stale frame, movie and sticky
failure cases under ASan/UBSan. It is not a GPU completion fence or a full Shop
frame test. A final coordinator must still bind the proof into an immutable
submitted snapshot and accept it only after actual presentation ACK and a
matching aspect/layout, including preview overlap.
