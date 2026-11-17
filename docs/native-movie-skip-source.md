# Original movie skip gate qualification

This focused test executes the exact original `14CE04` post-frame decision tail,
ending at `14CF20`, after the earlier loop has obtained a displayable frame. It
pins the complete private `unit_0013.cpp`; generated instructions and media are
not committed. No decoder, playback, save access, or desktop input is exercised.

The native predicate is:

- playback object's `+200` counter must be at least 31 under the original
  sign-extension/unsigned comparison;
- the original pad edge word at `ADEA30` must contain bit 3 (`8`, Start);
- the byte at `gp-28676` must be zero.

Only then does the handler return `2` (skip); otherwise it returns `0` and its
caller `14CFE4` continues playback. This is not a pause toggle. The test does not
reinterpret the counter as milliseconds or guarantee a precise time threshold.
Decoder completion/error return `1`, earlier waiting/scheduling, and teardown are
outside this deliberately bounded fixture.

896 combinations cover threshold boundaries, unrelated buttons, combined masks,
all representative inhibit-byte values including signed-negative values, dirty
incoming return registers, and the extreme counter value. All preserve the
original saved registers, return PC, stack restoration and read-only memory.
An altered source digest is rejected. The runner uses the existing compiler with
UBSan by default; no full game build is involved.

The Movie Theater list remains suspended during media, as documented separately.
This checkpoint adds no runtime keyboard shortcut, video ownership, new pause or
seek behavior. The PC Start binding and live playback require their own end-to-end
qualification; a menu navigation lease must not be borrowed for an invisible list.
