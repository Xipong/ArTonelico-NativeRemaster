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

The string services already used masked RAM through `ram_string`; their existing
address behavior is preserved deliberately. This change does not reinterpret
those historical strings as hardware accesses or remove their truncation limits.

## Executable verification

`tests/native_sysclib_cpu.cpp` includes the actual production installer and calls
its registered handlers. Independent byte loops establish expected values;
machine and diagnostic services outside the changed consumers are fixture stubs.
The optimized and ASan/UBSan runs each passed **12,966 checks**, including 800
randomized cases, high bytes, embedded NUL, truncation, 2 MiB mirrors, KSEG aliases,
MMIO early exits, crossing the 8 MiB admission boundary and full CPU preservation
apart from the ABI return register. Admitted calls perform no temporary string
allocation and no per-byte hardware read dispatch in this fixture.

```sh
python3 -m pytest -q tests/test_native_sysclib.py
ASAN_OPTIONS=detect_leaks=0 AT1_SYSCLIB_SANITIZE=1 \
  python3 -m pytest -q tests/test_native_sysclib.py
```

Leak detection was disabled in the ptrace-based executor; address and undefined
behavior instrumentation remained enabled. The fixture does not measure game
frame rate or replace IOP module execution, threads, devices or sound scheduling.
