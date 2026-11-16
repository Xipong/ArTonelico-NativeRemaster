# Native IOP memory and string services

The registered `sysclib` services in `runtime/src/iop/libs.cpp` now execute
bounded host byte algorithms from `iop/native_memory.hpp`. These are production
HLE consumers: the imported IOP call still uses its original ordinal, argument
registers and return register. No new guest ABI, scheduler state or save section
is introduced.

## Read and comparison contracts

| Service | Native operation | Preserved boundary |
| --- | --- | --- |
| `memchr` | Contiguous `memchr` spans, split at each 2 MiB mirror | Entire request must remain in the physical 8 MiB RAM window; otherwise original `read8` path |
| `memcmp` | `memcmp` equality fast path, then first unequal byte | Exact unsigned-byte difference, not merely its sign; either non-RAM request retains original reads |
| `strcmp` | Bounded `strncmp` spans without temporary strings | Original RAM-only aliases and 4,096-byte truncation; normalized -1/0/+1 result |
| `strncmp` | Same algorithm with the requested smaller limit | Original `min(n, 4096)` limit |
| `strlen` | Bounded zero-byte search | Original RAM-only aliases and 65,536-byte limit |

All end checks for the byte services use widened arithmetic. RAM mirrors are
split before passing pointers to the host library, so no operation reads the
padding after the physical RAM array. Device registers, scratchpad and ROM are
not admitted into the byte-service fast path. A request spanning the end of the
8 MiB mapping still follows the original early-exit order and device reads.

The RAM-only string services retain the masked address behavior previously used
by `ram_string`, including arbitrary virtual aliases and their truncation limits.
`strchr` and the destination of `strncpy` preserve their distinct bus behavior
described below.

## String copy contracts

| Service | Native operation | Preserved boundary |
| --- | --- | --- |
| `strcpy` | Bounded source scan, contiguous `memmove`, then NUL | Original 4,096-byte source cap and synthetic NUL at the cap; masked RAM destination; original destination alias returned |
| `strcat` | Bounded destination scan followed by the same copy | Original separate 4,096-byte limits for both strings; append position determined before any write; original destination alias returned |
| `strncpy` | Bounded source scan, contiguous `memmove`, then zero fill | At most 2 MiB output; no extra terminator when the source fills the limit; watched and non-RAM destinations retain ordered `write8` calls |

The former temporary strings captured their source before the first destination
write. A single contiguous `memmove` preserves that snapshot for both overlap
directions and for different virtual aliases of the same RAM bytes. A NUL or
padding is written only after the move. Wrapped copies keep the original string
snapshot fallback, so splitting a transfer cannot overwrite a later source span.

The `strncpy` fast path additionally requires an unwatched destination entirely
within the physical 8 MiB RAM mapping and one contiguous physical RAM span. Its
source remains RAM-only. Requests exceeding the existing 2 MiB output cap scan
only the prefix that can affect the result; these direct RAM reads have no device
side effects. `strcpy` and `strcat` preserve their original masked RAM writes.

## String search contracts

| Service | Native operation | Preserved boundary |
| --- | --- | --- |
| `strchr` | Native RAM searches in chunks of at most 256 bytes | Original unbounded search and NUL matches; chunk ends respect both the 2 MiB mirror and 8 MiB RAM mapping; outside RAM, original ordered `read8` and early exit |
| `index` | Bounded length and first-byte search | Original RAM-only 4,096-byte cap; NUL is absent because the former temporary string excluded its terminator |
| `strrchr` | Bounded length and last-byte search across RAM spans | Same 4,096-byte cap and NUL exclusion; returns the last matching virtual address |
| `strstr` | Bounded lengths, native candidate-byte search and span comparisons | Original separate 4,096-byte caps; first match, original haystack address for an empty needle, and no match extending past the capped haystack |

These searches allocate no temporary string, including at a 2 MiB mirror. They
preserve the caller's virtual address in returned pointers, including 32-bit
address wrap. `strchr` bounds host lookahead so an early hit or terminator does
not require scanning the remainder of a multi-megabyte RAM mirror.

## Executable verification

`tests/native_sysclib_cpu.cpp` includes the actual production installer and calls
its registered handlers. Independent byte loops establish expected values;
machine and diagnostic services outside the changed consumers are fixture stubs.
The final fixture executes **27,332 checks**; optimized and strict ASan/UBSan runs
passed. Coverage includes 800 randomized byte/comparison cases, 100 copy scenarios
for each of three handlers and 400 search scenarios for each of four handlers.
Targeted cases cover high bytes, embedded NUL, truncation, zero padding, both
overlap directions, 2 MiB mirrors, KSEG aliases, MMIO early exits, watched stores,
the 8 MiB admission boundary, virtual address wrap and full CPU preservation apart
from the ABI return register. The copy oracle uses an immutable pre-call RAM
snapshot and checks every resulting RAM byte plus the external destination stub.

Admitted calls perform no temporary string allocation and no per-byte hardware
read or write dispatch in this fixture. The final already-built sanitizer binary
reported:

```json
{"checks":27332,"allocations_per_native_call":0,"hardware_reads_per_native_call":0,"hardware_writes_per_native_call":0}
```

```sh
python3 -m pytest -q tests/test_native_sysclib.py
ASAN_OPTIONS=detect_leaks=0 AT1_SYSCLIB_SANITIZE=1 \
  python3 -m pytest -q tests/test_native_sysclib.py
```

Leak detection was disabled in the ptrace-based executor; address and undefined
behavior instrumentation remained enabled. The fixture does not measure game
frame rate or replace IOP module execution, threads, devices or sound scheduling.
