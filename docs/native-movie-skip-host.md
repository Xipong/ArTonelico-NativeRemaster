# PC Start to original movie skip

This focused qualification connects real SDL event structs/window ownership and
the production `desktop_input::State`/keymap mapping to the already pinned original
movie skip decision tail. No new runtime shortcut or hidden menu owner is added.

The AT1 semantic profile binds Start to **P** by default. The test rebinds it to H,
serializes the binding with the production writer, parses it again, and verifies
both default and restored mappings in normal and widescreen host environments.
It exercises short DOWN/UP pulses before an EE-frame advance, held-key stability,
OS repeat rejection, wrong-window rejection, focus loss, held-key suppression
when PC UI opens, blocked input, Escape not becoming Start, the previous Start key
remaining inactive after remap, and reserved host keys in hand-edited maps. SDL
controller Start also maps to the same bit; SDL A does not skip.

Each accepted mask reaches the original source gate. The gate still rejects the
pre-threshold counter and nonzero inhibit flag. No navigation lease is borrowed
from the suspended Movie Theater list. A wiring assertion checks that production
`window.cpp` preserves ordinary gameplay button mapping when no menu lease exists.

## Explicit test boundary

Between the sampled host mask and the original gate, the fixture models rising
edges as `now & ~previous` and writes the resulting edge word into test RAM. It
does **not** execute the complete `set_pad_buttons`/SIO/original pad-update chain.
Consequently this is not a full live playback or original pad-transport acceptance
test. Decoding, movie output, playback timing and pause/seek are not exercised.
The held-key case checks one modeled skip edge rather than repeated skip actions.

The fixture uses the existing SDL library, a dummy SDL window, the private pinned
AOT source, and UBSan. It neither reads nor mutates user saves, plays media, nor
requires a full game build. Only authored tests and this explanation are public.
