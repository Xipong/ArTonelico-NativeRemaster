# Static recompiler ELF bounds import

Pinned donor: `exoteric33/ps2-native-recomp@15a50b77a526f779befa7addb820478485947bdc`.
Imported slice: [f203a0ad](https://github.com/exoteric33/ps2-native-recomp/commit/f203a0ad66ea17b650d7435599116586e32c56f0).
MIT notices remain in `upstream/runtime/LICENSE`.

The static translator and C++/Python overlay scanners now ignore empty and
out-of-main-RAM headers; duplicate executable overlay headers cannot walk past
their declared slot or the 32 MiB main-RAM bound. Duplicate uninitialized,
non-executable segments with the same base are merged to their largest extent.
These are build/live-code-discovery corrections, not changes to game logic.

Local adaptation additionally checks the file offset + size in 64 bits and
rejects initialized bytes larger than their allocation or in-RAM segments whose
extent runs beyond main RAM, before allocation/copy. The donor patch did not
close those overflow/copy hazards. This is not a complete hostile-ELF parser
audit; symbol-table and other unrelated parsing paths were not redesigned.

Validation:
- Synthetic upstream fixture: old parser/scanner fails both expectations; new
  parser/scanner passes, including 50 overlay headers sharing two slots.
- Three malformed offset/size/extent cases reject cleanly; ASan + UBSan pass
  with leak detection disabled because this sandbox's ptrace prevents LSan.
- Python scanner returns exactly the same two slots as the C++ fixture.
- User-provided retail AT1 boot ELF: old/new entry point, segment address,
  allocated/initialized sizes, executable flag, entire segment byte digest,
  code/file ranges and window list compare byte-for-byte unchanged. No game
  data is committed.

Run `python -m pytest -q tests/test_recompiler_elf_bounds.py`.
`AT1_ELF_SANITIZE=1` enables ASan/UBSan (under ptrace use
`ASAN_OPTIONS=detect_leaks=0`). The upstream `ps2discinputtest` also includes
its original imported fixture; full-runtime Windows execution is still a
separate verification step.
