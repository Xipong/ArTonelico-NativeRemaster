# Reyvateil option menu dispatch prerequisite

This private-input fixture executes original stage-1 initializer `2D4F18` and
update `2D4FE8` with capture-only popup, actor-data and destination adapters.
The original option-label pointer table is read from the hash-pinned private ELF
into temporary RAM, never committed. Popup binding records the original 3 by 1
shape; actual widget construction/navigation is not part of this small fixture.

Across 270 actor-ordinal, option, level, details-count and selector-result cases:

- initializer writes all three original option-label records and dims the parent;
- Cancel dims the option popup and returns 1 to its caller;
- option 0 opens stage 2 when cached level is positive, otherwise stage 4;
- option 1 opens stage 5 only when the captured details query is positive;
- option 2 invokes the original Song Magic wrapper with the actor ordinal;
- after Confirm, the original code requests portrait `302 + actor ordinal`,
  restores the popup, restarts the stat template and refreshes the heading;
- inactive selector results do not dispatch children or issue portrait requests.

Nested framework execution, Song Magic, portrait/resource unlock work, stat fades
and heading refresh endpoints are captured, so no gameplay or save mutation runs.
Signed negative levels are branch coverage, not a claim of reachable retail state.
This is not yet a native child owner, image/presentation proof or actual pad-input
navigation test. The runtime follow-up must prove the nested `2D4EE0` frame and
keep stages 2 through 5 closed until their own guards are qualified.
