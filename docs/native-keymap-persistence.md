# Native key binding persistence

The host controls editor writes `keys.ini` using a same-directory temporary
file and atomic replacement, rather than truncating the existing file.
Writes, flush, and close are checked. Failure removes the owned temporary file
and leaves the original intact. Defaults are used only when the destination is
absent, not when an existing file cannot be read. Startup and focus-return
reload use the same checked reader and atomic default creation. A failed load
keeps the current in-memory bindings and does not advance the reload timestamp.

The existing text editor still preserves comments and unrelated settings. A
content/existence snapshot is compared before creating the temporary file and
again immediately before replacement. Detected external changes refuse saving.
This is not a filesystem compare-and-swap: an uncooperative process writing in
the final check/replace interval can still race. No automatic retry overwrites
an observed external edit.

Bindings remain usable for the current session if persistence fails. Controls
shows `Not saved: session only.` and the log includes the reason. The file's
reload timestamp is updated only after a successful replacement.

Targeted tests execute production transaction code with short-write, EINTR,
write/flush/rename failure injection; actual read/open failure and injected mid-read errors; external edits;
missing-file defaults; nonregular destination refusal; and the extracted host
save/feedback path. The Windows API branch is source-reviewed, not run here.
These tests do not claim power-loss durability or multi-process locking.

The host's expected snapshot now survives between load and edit, so an external
change made before Save is detected too. The explicit Save displayed bindings
button retries a failed save without a mapping change. Unknown baselines,
external deletion, and missing-to-new transitions refuse saving. Detected stale
content forces a reload on the next PC-menu open/focus-return even if its mtime
is unchanged. A successful load or save advances the baseline; an I/O failure
does not.

POSIX writes permit at most 16 retries for consecutive EINTR failures. A
successful short write resets the counter; a persistent signal storm fails
safely instead of blocking the UI. The atomic-file regression covers both
a transient interruption and a persistent storm with a bounded process timeout.

Mouse movement no longer drives either analog stick. Older `keys.ini` files may retain
`mouse_stick`, `mouse_speed`, `mouse_invert` and `mouse_deadzone`; those settings
are ignored without rewriting the file. Mouse buttons, wheel bindings and the
absolute in-game pointer still work.
