# Incremental VU program generation

Imported from MIT-licensed ps2-native-recomp:
- [a47917b959a633e142b451f8efdeb4cd7f8398b4](https://github.com/exoteric33/ps2-native-recomp/commit/a47917b959a633e142b451f8efdeb4cd7f8398b4): stable recording-order groups and write-only-if-changed output.
- [24c54817d0427257f01092ccd50848c412000320](https://github.com/exoteric33/ps2-native-recomp/commit/24c54817d0427257f01092ccd50848c412000320): signed filesystem clock ordering and ARM-safe test flags.

The upstream copyright and MIT license remain in `upstream/runtime/LICENSE`.

The offline `vurecomp` tool now groups recordings by their file times, keeping
previous full groups untouched when later recordings arrive. Identical generated
files are not rewritten, preserving their timestamps for incremental build tools.
Jump targets remain with their original recorded program. Live compilation passes
no recording times and retains the previous key-order grouping. The generated
instruction bodies are unchanged: only grouping and file emission are modified.

Validation: compile only the small vurecomp test tool, then run
`python upstream/runtime/tests/vurecomp_incremental.py --vurecomp /path/to/vurecomp`.
The upstream synthetic regression checks unchanged reruns, append, target
promotion, removal, table/body correspondence and generated C++ syntax. It needs
no game data. Clang 19 passes all checks against current runtime headers. No full
game build or in-game speed improvement is claimed; this avoids redundant future
compilation work after gathering additional VU recordings.
