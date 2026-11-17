# Source-bound Song Magic keyboard

Main-menu ID 5 (original 詩魔法) receives keyboard ownership only through the
original 2cada8 wrapper. This is source-only input; there is no fabricated mouse
hit map. The existing host remapping/focus policy and original game consumers
remain in charge of controls.

## Source identity

The pinned unit0072/ELF anchors identify wrapper entry 2cada8, initialization
completion 2cad84, wrapper return 2cadc0, and draw 2ca7ec through 2ca870.
The 15520-byte object must descend from main return 2bf3b4. The wrapper's saved
return at entrySP-16 and inner return at object-8 are checked. Its mode field
object+15488 must be -1: the targeted alternate entry 2cadcc is not admitted.

The exact lifecycle table is 2ca6f8/2ca7a8/0/2ca7ec, with one initialize/update
pair 2ca980/2caaa0. The sole framework must be at object-16, caller 2cad90,
initial/current stage 0. Unknown recursion, mode, stage or callback changes
revoke ownership. A completed native draw and successful presented-frame ACK
are required, including after focus regain and parent resume. Geometry fallback
can preserve this keyboard lease, but never grants pointer geometry.

## Validation boundary

Focused combined owner tests execute the original tab consumer 2caf10 -> 11e830
and song-list consumer 31bfc4 -> 142294 -> 11e830. Neutral, confirm and cancel
are actual native results without synthetic result stubs or pad rewrites.
Both aspect modes cover mode/stage drift, nested framework rejection, focus,
callback mutation, failed presentation and destructor lifetime. This does not
claim visual validation, song playback, spell application or a full game run.
