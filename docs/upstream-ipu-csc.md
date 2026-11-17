# IPU CSC byte batching

Imported the `get_bytes` change from MIT-licensed ps2-native-recomp commit
[e70eec5f6d3cd5973d2f2277593da44d67f2c509](https://github.com/exoteric33/ps2-native-recomp/commit/e70eec5f6d3cd5973d2f2277593da44d67f2c509).
The upstream copyright and MIT license remain in `upstream/runtime/LICENSE`.
The unrelated Windows profiler change is not imported.

The CSC macroblock reader copies already-buffered aligned bytes together instead
of calling `get(8)` 384 times. Unaligned input uses the existing `bits_at`, and a
byte that requires more input still calls the original `get(8)`. DMA fetch timing,
starvation, atomic rollback, CSC conversion and macroblock commit are unchanged.

`python tests/test_ipu_csc_bytes.py` compiles extracted production functions and
compares them with the old byte loop over 5,184 combinations of all bit offsets,
input boundaries, partial DMA availability and read sizes. It compares bytes,
cursor, fetched data, fetch positions and failure status, then retries starved
reads from the rolled-back cursor. Both GCC and Clang pass. Production `ipu.cpp`
passes syntax checking. No full game build, FMV playback or performance claim.
