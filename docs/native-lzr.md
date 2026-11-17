# Native general LZR resource decoding

`native/at1_native_lzr.cpp` now consumes the retail resource decoder's live
token stream. This applies to arbitrary LZR resources reaching the recovered
decoder, including resources outside the predecoded nine-font package. The
production resource instrumenter inserts the call into actual generated AOT;
there is no new dispatch observer, host allocator, sidecar asset dependency or
alternate ownership model.

## Recovered consumer and source binding

The binding is the SLPS-25604 ELF with SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
The original resource loader calls the LZR wrapper at `0x1039C4`. That wrapper
checks the header, allocates through the original guest allocator and builds
the decoder descriptor in its own guest stack frame.

| Original seam | Contract retained |
| --- | --- |
| `0x1024B8` | Real resource-loader call to the LZR wrapper |
| `0x1039C4` | Wrapper receives compressed bytes in `a0` and output-size pointer in `a1` |
| `0x103A44` | Original call to allocator `0x100388`, alignment 16 and decoded length |
| `0x103A4C` | Original allocation continuation; constructs the descriptor |
| `0x103A78` | Original call to decoder `0x1037BC` |
| `0x1037F0` | Native batch opportunity at the original token boundary |
| `0x1039AC` | Original produced-size store and leaf return |
| `0x103A80` | Original wrapper size check, output-size store and restoring epilogue |
| `0x1003C0` | Original free owner; the returned bytes remain an ordinary mutable guest allocation |

The decoder descriptor contains six little-endian 32-bit words:

| Offset | Value |
| --- | --- |
| `+0` | Allocated output pointer |
| `+4` | Produced size, written by the original completion |
| `+8` | Flag-byte pointer |
| `+12` | Number of flag bits; two per token |
| `+16` | Payload pointer |
| `+20` | Declared payload length |

At the token boundary, `s0` retains the compressed header, `s1` the caller's
output-size pointer and `s2` the allocation length. The native admission checks
their consistency with the descriptor and header. It requires the actual
wrapper return address `0x103A80` and original stack relationship.

`tools/instrument_resource_units.py` pins the complete original decoder
`0x1037BC..0x1039C4` and wrapper `0x1039C4..0x103AC4`, as well as the existing
loader/allocator bodies and direct-entry IDs. The decoder AOT SHA-256 is
`0bb25edfa165f4460827b99883391244bf94a394a6e8f79e9c326615ed4ef100`;
the wrapper AOT SHA-256 is
`e602bbd1f1cda6c876d43c5353eb82c106ce127cf76623ad4ee7dc49fc612ea5`.
Live guest instruction sentinels also reject patched seams. A differently
seeded translation, changed loop cost, duplicate hook or incompatible body is
rejected before producing instrumented output.

## Bounded work with exact original continuations

The host codec handles all four token kinds: single literal, length-prefixed
literal run, repeated byte and 12-bit-distance/4-bit-length back-reference.
Literal runs use bounded `memcpy`; repeated bytes use `memset`. Overlapping
back-references copy forward in disjoint chunks so newly decoded bytes can be
repeated, matching the original decoder.

Each call plans at most 256 complete tokens in fixed stack storage. It validates
the whole selected batch before modifying either guest memory or CPU state:

- Source header, flags, payload, output allocation, stack and output-size spans
  must fit canonical EE RAM without wrapping.
- Input, destination and active stack cannot alias; the destination also cannot
  overwrite the output-size pointer or decoder/wrapper instructions.
- Every token must fit its declared input and output extents. A back-reference
  must be nonzero and refer to bytes already produced.
- A terminal batch must consume the declared payload and produce exactly the
  declared output size.
- Watched memory, inconsistent cursors/registers and changed source instructions
  keep the original AOT path.

There is no allocation or callback after admission. A malformed token anywhere
in the selected batch therefore leaves that batch's input CPU and RAM unchanged.
Completed earlier batches remain ordinary guest progress. This is not a promise
of whole-resource rollback: a later malformed batch resumes the original decoder
at that token boundary, preserving its existing behavior.

Virtual time is unchanged. The native codec charges the exact original token
cost, including its flag-position-dependent branch route and byte-loop branches.
A token which could cross an original preemption point remains with AOT. Its
unchanged inner loop can stop at `0x1038C8`, `0x103904` or `0x10394C`, and the
outer loop resumes at `0x1037F0` as before. Finishing a native batch reproduces
the original low 64-bit register values and preserves every upper register
half. It then continues at the original token or completion label.

The codec retains no host pending state. Thread switches, depth-limit unwinds,
quick-save/load, allocator failures and the wrapper's allocation/free lifetime
continue through the existing guest CPU, stack and RAM state. The existing
native font package can still bypass decompression entirely; its prepare/finish
hooks compose with this general decoder hook.

## Build, replay and export

The public native sources and runtime mirrors are part of the resource adapter
inventory and resource instrumentation receipt. CMake and the Windows build
driver compile the codec; source replay requires the complete adapter pair.
SOURCE and PLAYER validation require its canonical/runtime bindings, source
files and the three-hook resource receipt. A missing or altered adapter cannot
be hidden behind a current font-package receipt.

## Verification

Run the actual-AOT differential and composition checks from a fresh checkout:

```sh
python3 tests/run_portable.py --compiler g++ --aot \
  --suite test_native_lzr.py \
  --suite test_instrumentation_composition.py \
  --suite test_native_slice_pipeline.py \
  --output /tmp/at1-native-lzr-checks
```

For a strict sanitizer run using that generated tree:

```sh
AT1_GENERATED=/tmp/at1-native-lzr-checks/aot/generated-raw \
AT1_LZR_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
python3 -m pytest -q -s tests/test_native_lzr.py
```

The harness extracts the unchanged production-seeded AOT bodies and the actual
instrumenter's transformed bodies. It compares the complete `Cpu`, including
the instruction budget and all upper register halves, and all 32 MiB of guest
RAM after every controlled preemption and return. Synthetic inputs cover all
four modes at all four flag positions, zero and maximum lengths, overlapping
references, distance 4095, multiple batches, watched fallback and late-invalid
batch rejection. The actual original wrapper, allocator, depth-limit suspension
and free execute in both sides; the freed heap must return to its initial state.

The fixture uses the production integer/MMI memory helpers. Its GCC build omits
unneeded VU headers and allows the original Clang tail-call attributes to be
ignored. This does not relax the complete runtime's compiler requirements.
Interrupt state and scheduler callbacks are controlled test boundaries; the
fixture does not boot the game, run the renderer or establish an FPS result.
