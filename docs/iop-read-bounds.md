# Bounded ioman read staging

The production ioman `read` handler calls `io::read_to_iop`. Its ROM/raw-disc
fallback previously allocated the entire guest request even after calculating
how few bytes remained. Requesting `UINT32_MAX` from a 14-byte ROM file could
attempt a 4 GiB allocation before returning eleven bytes from position three.

The fallback now allocates and reads only the available byte count. Native-span
reads, byte-dispatch watches, EOF, invalid-fd handling and position updates are
unchanged. This is a resource-exhaustion fix, not a new native subsystem.

`python -m pytest -q tests/test_iop_read_bound.py`

Set `AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0` for ASan/UBSan. The fixture
executes production io.cpp using synthetic raw-disc and IOP RAM destinations;
an allocation guard fails requests above 8 KiB without actually allocating GB.
It verifies ROM/raw fallback, watched/unwatched publication, normal/INT_MAX/
UINT_MAX requests, untouched destination guards, positions, EOF and invalid fds.
