# IOP file-state restore safety

This is a save-state correctness fix, not a new native subsystem.

`io::state` used to clear the live descriptor table before reading the replacement.
A truncated section could therefore destroy or partially replace open files. It
also accepted inconsistent ROM file sizes; the real `io::read` then trusted that
size when copying from the smaller restored memory vector.

Restore now parses into a temporary table and validates descriptors (3..63),
duplicates, the 61-descriptor limit, positions, memory backing and boolean bytes
before swapping it into service. Invalid/truncated sections throw without changing
existing descriptors or their positions. Memory-backed state is capped at 64 KiB
before allocation; the only currently supported ROM file, ROMVER, is 15 bytes,
including its terminating `\n`.
This limit must be deliberately revisited if larger ROM files are introduced.

The existing serialization order and widths are unchanged. Valid ROM and disc
states remain byte-for-byte compatible; no save version bump is required. This
is section-level atomicity, not a claim that loading all other runtime sections
is transactional. Disc metadata is not revalidated against a newly mounted image.

## Regression

`python -m pytest -q tests/test_iop_file_state.py`

`AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python -m pytest -q tests/test_iop_file_state.py`

The fixture executes production `io.cpp` and `state.hpp` with disc functions that
throw if reached (ROM reads and disc EOF need no disc backend). It independently
writes the old ABI, checks all byte truncation positions, malformed bounds and
flags, duplicate/invalid descriptors, oversized vectors, empty ROM/table, full fd
table and maximum disc size. All 248 checks pass in strict and ASan/UBSan builds;
the pre-fix implementation fails the same regression. No game assets are used.
