# Native file reads without sector staging

The existing `AT1PAK01` reader supports exact unaligned byte reads and verifies
each nonzero 64 KiB block before caching it. Until this change, `iop::io::read`
still rounded every file request to 2048-byte sectors, allocated another vector,
copied the rounded data into that vector and then copied the requested bytes to
the caller. The native container did not need that intermediate representation.

## Executed route and compatibility boundary

`upstream/runtime/runtime/src/iop/io.cpp::read` now passes native-data reads to
`disc::read_exact_bytes`. This calls the existing backing reader directly with
the file's absolute byte offset and clamped requested size. It adds no second
file handle, index, cache or resource format.

The real consumers of `io::read` are the `ioman` read HLE, both existing FILEIO
RPC layouts and the IOPHEAP `sceSifLoadIopHeap` transfer in `iop/sif.cpp`. Those consumers
already own staging buffers and copy them to guest RAM only after a successful
return. This change removes only the inner sector vector. It preserves their
guest publication points, RPC completion, scheduling and remaining copies.

Raw ISO and callback-backed compatibility discs keep their sector route,
including historical short-read zero padding. CDVD sector consumers are also
unchanged. This is a native byte I/O improvement inside the current compatibility
boundary, not removal of IOP, ISO9660 or the game's CDVD APIs.

## Contracts

- Exact byte reads validate the image bounds with subtraction, avoiding offset
  addition overflow. Closed readers, invalid destinations, short reads and
  native pack CRC errors fail; no missing data is silently filled with zeros.
- Empty file requests return without reading, allocating or advancing the file.
  Unknown file descriptors still return the existing error even for an empty read.
- Native pack exceptions propagate before the file position advances. A failed
  multi-block read can modify the caller's staging buffer but is not published
  to guest RAM by the existing consumers. This guarantee is per read call:
  IOPHEAP retains earlier successful chunks if a later chunk fails, as before;
  it does not roll back a complete file transfer.
- The file descriptor structure and serialized `iopio` fields are unchanged.
  Saved position and native/raw selection continue to belong to their existing
  owners; no new state version is introduced.
- Existing disc time and byte counters cover the native route. Its byte counter
  now counts exact requested file bytes, not sector-rounded staging bytes. It
  does not count physical disk traffic; the pack's block cache is unchanged.

## Reproducible CPU checks

```sh
python3 tests/run_portable.py --suite test_native_file_io.py \
  --output /tmp/at1-file-io-checks
AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
  python3 -B -m pytest -q -s tests/test_native_file_io.py
```

The fixture compiles the actual `io.cpp`, `disc.cpp` and staged
`at1_game_data_pak.cpp` with a C++20 host compiler. It supplies only the unused
kernel tracing flag; linker garbage collection drops unexecuted IOP scheduler
functions. Neither the file reader nor the pack decoder is mocked.

Synthetic ISO and native-pack inputs contain the same deterministic file,
unaligned sector/block boundaries, a sparse zero block and an empty file. The
suite checks 2048 random reads per route, boundary reads, exact end-of-file
behavior, null empty reads, native CRC and post-open truncation failures,
overflow refusals, legacy short-read padding and the byte-level saved-fd ABI.
Files are created in temporary paths containing spaces and Cyrillic characters.
No original assets or user saves are modified.

An allocation counter surrounds only production `io::read` calls after warmup.
The emitted report compares 4096 reads of 17 bytes in each route, counting
temporary allocations and requested bytes. This isolates the removed sector
staging cost. It is not a game frame-time, physical-disk or GPU benchmark, and
provides no claim about FPS. Full Windows/gameplay acceptance still requires
the complete game data and supported runtime environment.

The isolated Linux run completed all five cases, including 29,211 C++ checks;
the same cases passed with AddressSanitizer and UndefinedBehaviorSanitizer.

| Same 4096 requests of 17 bytes | Existing raw sector route | Native byte route |
| --- | ---: | ---: |
| Temporary allocations inside `io::read` | 4096 | 0 |
| Bytes requested from the backing reader | 8,388,608 | 69,632 |
| Serialized state for the single open file | 37 bytes | 37 bytes |

These counts describe the exercised host paths. Native packs still validate and
cache 64 KiB blocks, so the requested-byte reduction is not a proportional
reduction in physical storage reads.
