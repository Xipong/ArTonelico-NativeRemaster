# Movie Theater original input source qualification

This checkpoint is test-only. It does not yet add a Movie Theater desktop owner
or play video/audio, trigger auxiliary sounds, write unlocks, or mutate saves.

Extra row 5 dispatches `2D4344 → 2D7034` (return `2D434C`). Its wrapper allocates
4000 bytes; the one-stage initializer/update are `2D6DC4` / `2D6F10`.

The initializer compacts 23 source entries from `896A00`, stride 16. A row holds
a label pointer, movie command ID, optional music track ID, and optional auxiliary sound
ID. The original selector uses the compact index, not the movie ID as a row.
Availability is read from 23 bytes at `C3F887`. Index zero is always included,
even if all flags are zero. The count is stored at owner+3976, compact u16 indices
at owner+3928 and label records at owner+3328.

The test executes the original compaction up to the list-construction boundary,
then the actual table-selecting constructor and record assignments with style
index 7. This means ten visible rows and template `434CA0`, not seven rows.
Original initialization/activation prefixes and the full original update execute.
Presentation layout and auxiliary initialization remain explicit test boundaries.

26 availability layouts cover all single unlocks, no flags, all flags and a sparse
list. Every resulting row is exercised with neutral, Up, Down, Confirm and Cancel.
The first row's unconditional availability, index/label mapping, navigation bounds,
return values and unchanged unlock bytes are checked.

Movie/auxiliary-sound/audio endpoints record commands only. Tests verify their ordered
sequence, including auxiliary sound start/stop pairs, music stop/play/fade and the two
original movie dispatch variants. The actual media decoders, files, asynchronous
playback and live-game presentation are intentionally outside this qualification.
