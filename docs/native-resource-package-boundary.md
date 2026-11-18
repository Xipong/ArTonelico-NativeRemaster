# Owning native resource package boundary

`at1_resource_package.hpp` and `at1_resource_package.cpp` form the owning,
CPU-independent package module. Its implementation can be compiled and linked
with only the resource manifest, identity and provider headers, plus the C++20
standard library. It needs no PS2 memory, CPU, state-stream, SDL or GPU symbols.

This is an implementation separation, not a new resource format or a relaxation
of admission. Package SHA-256, source/ELF bindings, names, extents, decoded digests
and TIM2 envelopes retain the existing checks. `load_owned` retains the supplied
allocation; immutable published catalogs survive package reloads.

`at1_resource_file.hpp/.cpp` owns cold-boot filesystem transport for the blob
and fixed native-directory layouts. `read_package_file` returns an owned byte
snapshot, not admitted resources. The caller still has to pass those bytes through
Package admission. The transport has no CPU/guest/global-state dependencies.
`at1_native_resources.cpp` remains the owner of `Session`, the loaded-ELF gate,
guest allocator continuations, RAM copies, pending frames and state serialization. No live backend switching or hot reload is introduced. All three
translation units must be linked. The runtime mirror, CMake consumer, producer
receipt and SOURCE/PLAYER inventories include the new unit. Historical bundles
which retain their self-contained implementation do not acquire this dependency.

## Focused acceptance without original assets

```
AT1_RESOURCE_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python -m pytest -q \
  tests/test_resource_package_implementation.py \
  tests/test_resource_package_boundary.py tests/test_resource_package_delivery.py \
  tests/test_resource_directory.py tests/test_edit_native_resources.py \
  -k 'not recovered-default and not recovery'
```

The isolated implementation test links the production parser with no guest
headers/stubs. Independently authored TIM2/LZR fixtures exercise copy/owned loads,
rebound malformed inputs, catalog lifetime and stable resource identity. The edit
suite executes the actual generated binding and Session for both blob and
native-directory inputs. The delivery helper tests cover historical dependency
selection and retained split evidence; they do not constitute a full PLAYER
export or game build.

The excluded recovery cases require the original bundled font blob and ELF.
Actual-AOT TIM2 consumer, Windows builds, graphics and live gameplay require
separate acceptance. Disabling LeakSanitizer is only needed in ptrace-restricted
runners; it does not claim leak coverage.

The file transport extraction is tested independently with authored packages,
malformed extents, missing/truncated members, directory/member symlinks and
corrupted payloads. Corrupted same-size bytes can pass transport but must fail
Package admission. The transport preserves the former Session behavior, including
ignoring extra directory files and not promising atomic no-follow reads.
Run `tests/test_resource_file_boundary.py` with the same sanitizer settings above.
The existing generated-binding Session tests cover the actual new call site.
