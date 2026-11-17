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

The initial isolated Linux run completed all five cases, including 29,211 C++
checks. Its older sanitizer mode allowed UBSan recovery; the strict follow-up
below supersedes that exit-status-only evidence.

| Same 4096 requests of 17 bytes | Existing raw sector route | Native byte route |
| --- | ---: | ---: |
| Temporary allocations inside `io::read` | 4096 | 0 |
| Bytes requested from the backing reader | 8,388,608 | 69,632 |
| Serialized state for the single open file | 37 bytes | 37 bytes |

These counts describe the exercised host paths. Native packs still validate and
cache 64 KiB blocks, so the requested-byte reduction is not a proportional
reduction in physical storage reads.

## IOPHEAP publication through the existing RAM owner

The `sceSifLoadIopHeap` method-3 consumer in `iop/sif.cpp` now uses the existing
`iop::put_ram` owner from `iop/libs.cpp` to publish successful file reads.
Ordinary contiguous chunks use `memcpy`; chunks crossing the end of IOP RAM
retain the original mirrored writes. The reader, 64 KiB staging buffer, file
lookup rules, success/error results and per-chunk publication boundary remain
the same. This removes the consumer's separate byte loop; it adds no new
filesystem API, cache, package format or public transfer abstraction.

The file descriptor closes on both success and an exception. A CRC or short-read
failure after earlier successful chunks still leaves those chunks published;
the failed read's staging bytes are never copied to RAM. This is not a whole-file
transaction. The filename uses the existing 4096-byte bounded EE text reader,
including EE RAM wrapping, instead of constructing an unbounded host C string
from a guest pointer. Normal slash, case and ISO version-suffix handling stays
with the existing `io::open` and disc index.

`tests/native_iopheap_cpu.cpp` includes the full production `sif.cpp` translation
unit and invokes the exact internal method body used by the registered server.
It links production `libs.cpp`, `io.cpp`, `disc.cpp` and `at1_game_data_pak.cpp`;
the fixture supplies memory arrays and the unused kernel tracing flag. Linker
garbage collection drops unexecuted scheduling functions. The RPC queue,
completion timing, SPU2 and game execution are outside this fixture.

The same `test_native_file_io.py` command now also checks raw and native-pack
transfers into contiguous, mirrored and uint32-wrapped destinations, EE filename
wrapping, empty/missing files, descriptor exhaustion, and CRC/truncation failures
after multiple completed chunks. The fixture compares the entire 2 MiB IOP RAM,
including untouched regions, and checks descriptor reuse after failure.
The IOPHEAP-stage optimized host suite passed **10 cases / 29,558 C++ checks**.
The earlier sanitizer invocation also exited successfully, but did not disable
UBSan recovery. The final strict suite below covers these cases again.

A separate component measurement alternates the old exact publication loop and
the production `put_ram` path for nine samples of 1024 copies of 65536 bytes.
The observed optimized Linux run measured **25.853 us → 1.808 us median per
contiguous copy**. Both copies produced identical bytes. The staging allocation
and byte count do not change; this measures only the copy component, excluding
file I/O, RPC scheduling, audio decoding and frames. The test deliberately has
no speed threshold because host scheduling and sanitizers change these times.

This is a completed file-consumer improvement within the IOP compatibility
boundary, not native replacement of the game's sound driver or SPU2. Full game
audio, save and timing acceptance still needs the retail environment above.

## Bounded whole-file reads for modules and LOADFILE

`disc::read_file(path, limit, out)` now serves two additional production
consumers: `kernel::read_disc_file` in `iop/cdvd.cpp` and SIF LOADFILE's
`load_ee_elf` in `iop/sif.cpp`. Both retain their existing 64 MiB host allocation
bound. The shared reader rejects missing files, directories and excessive sizes
before allocating. Empty files complete without backing I/O.

For `AT1PAK01`, the reader checks the file extent using 64-bit arithmetic, then
reads exactly the declared file bytes. It publishes its local buffer only after
the complete read succeeds. A CRC error, invalid extent or short container read
leaves the caller's output empty. The original pack's 64 KiB block cache and CRC
checks remain in use; there is no second index or cache.

Legacy whole-file reads retain sector rounding and zero padding, including the
callers' distinct treatment of a false return. The CDVD helper historically
accepted the zero-filled buffer; LOADFILE discarded it. Partial nonzero legacy
reads still reach the ELF validator and yield `KE_ILLEGAL_OBJECT` (-201), while
an entirely failed read yields `KE_FILEERR` (-203). The new helper preserves
those conventions instead of imposing native-container errors on raw discs.

`tests/native_loadfile_cpu.cpp` invokes the production `load_ee_elf` body and
ELF parser from `sif.cpp`, linked with the actual disc/pack readers. Only guest
RAM and the diagnostic watch callback are fixtures. Tests load a complete ELF
and a named section, verify untouched memory and reply fields, and confirm that
native CRC/truncation failure publishes neither segment/section bytes nor reply.
The existing file fixture also executes the real CDVD whole-file consumer.

The combined file, module, LOADFILE and IOPHEAP suite passes **18 cases /
29,713 C++ checks**. All 18 also passed AddressSanitizer and
UndefinedBehaviorSanitizer after the merged empty-state-span fix, with
`-fno-sanitize-recover=all` and fatal runtime diagnostic options. No sanitizer
diagnostics were observed; LeakSanitizer was disabled. These results do not
imply runtime/game execution.
The separate pack/export suite passes **37 cases** using workspace temporary
storage with the producer's unchanged free-space reserve.

For the same synthetic **356,803-byte** file, the native whole-file request is
**356,803 bytes**, compared with **358,400 bytes** for the retained sector route.
Output bytes match. This measures logical host requests and staging size, not
physical PAK I/O or a game load-time improvement. ISO9660/LBA lookup, guest ABI,
IOP scheduling, state format and user saves remain with their existing owners.

## Strict sanitizers and empty state spans

A strict rerun of the combined suite exposed two existing failures while
restoring the native/raw file-descriptor state. An empty `File.memory` vector
called `state::Reader::bytes(nullptr, 0)`, whose `memcpy` argument violated its
nonnull contract despite the zero length. The old UBSan recovery mode allowed
the process to exit successfully, so an exit-code-only helper hid the diagnostic.

The integrated `ecb328b` change makes both `state::Reader::bytes` and
`state::Writer::bytes` return immediately for an empty span. Nonempty reads and
writes, bounds checks and the serialized representation are unchanged. The
existing file-state fixtures still produce the same **37 bytes**; the separate
state-layout suite passes **52 tests**. No original game data or user save is
rewritten.

The file-I/O sanitizer build now uses `-fno-sanitize-recover=all`, so undefined
behavior cannot be hidden by a successful exit after recovery. The final strict
ASan/UBSan run passed **18 tests / 29,713 C++ checks**, with no failures, errors or
skips. LeakSanitizer remains disabled because of the execution environment.
The earlier failing log and the successful rerun are kept as separate evidence
in [the integration report](native-first-integration-2026-11-16.json). Sanitizer
copy timings are diagnostic overhead and do not replace the optimized component
measurement above.

## Verified native transfers without whole-request staging

The next native slice connects the existing `AT1PAK01` cache directly to seven
executed guest-memory consumers. `Pak::read_spans` validates and pins every
nonzero block in a request before invoking the first publication callback.
`disc::read_native_bytes` exposes that transaction through the current mounted
reader; no second container format, file index, decoder, or background worker is
introduced.

| Production consumer | Native publication | Retained compatibility owner |
| --- | --- | --- |
| `ioman` file read | Verified spans into ordinary IOP RAM | fd limits, position, return code |
| `cdvdman` asynchronous read | Same direct IOP publication | existing job, ready probe, delay, callback/wakeup |
| `cdvdman` stream read | Same direct IOP publication | original stream admission and position |
| `cdvdfsv` read to IOP | Same direct IOP publication | existing RPC job and completion |
| `cdvdfsv` read to EE | Verified spans clipped to admitted EE bytes | full sector validation and one watch notification |
| FILEIO synchronous layout | Verified file spans into EE | existing packet classification and synchronous reply |
| FILEIO asynchronous layout | Same direct EE publication | acknowledgment, reply header/body and completion packet |

Each consumer previously copied cache blocks into a request-sized vector, then
copied that vector into guest RAM. The admitted native paths now copy the
verified cache data directly to its final destination. The whole request is
still verified first: a CRC error, post-open truncation, or allocation failure
while preparing its blocks publishes no payload. File and stream positions,
completion events and callbacks are not advanced by such source failures.
The asynchronous FILEIO protocol retains its existing pre-read acknowledgment;
that word is not a completed file reply.

The cache still has four 64 KiB FIFO slots. An ordinary read reuses their
storage; a transfer pins immutable shared owners until publication finishes.
Evicting a pinned slot allocates a replacement block instead of overwriting
bytes that a pending callback will use. Common transfers covering at most four
blocks keep their span plan on the stack. Source validation and plan allocation
finish under the reader lock, then callbacks run unlocked. Cache eviction and
even reopening the reader from a callback cannot invalidate an in-flight
snapshot. Callback-thrown exceptions do not have a rollback guarantee.

This is not unbounded streaming into guest memory: retained block bytes remain
proportional to the admitted request, with the original 2 MiB IOP or remaining
32 MiB EE limits supplied by the callers. The change removes the additional
contiguous request buffer and one payload copy, not the need to retain validated
bytes until the transaction is ready. Raw and callback-backed disc sources keep
their previous sector/staging route. IOP watches, scratchpad, MMIO and requests
leaving the physical RAM window retain their original staged byte-dispatch path.
The file-descriptor state representation remains unchanged.

The FILEIO dispatcher is now a named production function used by its registered
server and the CPU fixture. Packet layouts, legacy packets under the modern
protocol, result codes and reply ordering use that same implementation. The
destination is captured before payload publication, including when a caller
places its request packet inside its destination; the data watch consequently
reports the actual destination instead of re-reading an overwritten address.

### Reproduction and measured scope

```sh
python3 -m pytest -q tests/test_native_pak_spans.py \
  tests/test_native_disc_transfer.py tests/test_native_fileio_spans.py
AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  UBSAN_OPTIONS=halt_on_error=1 python3 -m pytest -q \
  tests/test_native_pak_spans.py tests/test_native_disc_transfer.py \
  tests/test_native_fileio_spans.py
```

The three new suites cover **58 cases**: pinned snapshots and 11 injected
allocation refusals, five production ioman/CDVD consumers, and both FILEIO
layouts plus old packets under the asynchronous protocol. They compare complete
guest memory, failure/retry progress, notification/reply order, mirrored IOP
destinations, partial EE tails, EOF/empty/bad descriptors and in-memory ROM
fallback. The same cases passed strict ASan/UBSan builds; LeakSanitizer was
disabled. Existing publication, native-file and PAK/bootstrap suites also passed
their **1 + 18 + 37 cases**. These are component results collected in separate
runs, not an end-to-end game run.

For the same synthetic 327,680-byte request, the largest allocation inside each
admitted native consumer was **65,552 bytes**, versus **327,680 bytes** for the
retained legacy path on the tested GCC/libstdc++ host. A warmed small span read
required zero allocations. These are allocation observations, not peak process
memory, physical disk traffic, startup-time or FPS measurements. ISO9660/LBA,
IOP scheduling, guest ABIs and the original game logic are still compatibility
boundaries; this work does not claim removal of the complete IOP subsystem.
