# CPU-free owning resource package declaration

`at1_resource_package.hpp` exposes the existing `Package` declaration without
including `ps2/cpu.hpp` or the guest `Session` continuation API. The existing
`at1_native_resources.hpp` remains the compatibility header: it includes the new
header and retains Session and the existing namespace/aliases. No backend or
additional package format is introduced.

The Package class declaration is moved unchanged, including access control,
member order, method signatures, default manifest binding and ownership fields.
The owning vector, catalog snapshot, lookup views and load/load_owned admission
are not replaced. The implementation translation unit remains unchanged; guest
allocation/state/prepare/finish code is not enabled through this header. A
standalone declaration is not a standalone linked decoder library: consumers
still need the existing implementation and its link dependencies.

Tests pin the exact original class declaration, check canonical/runtime mirrors
and the three delivery inventories, then compile a translation unit with only the
four resource headers and standard library headers. No CPU/guest headers are
available in that compile. Host size/alignment and copy/move traits are compared
against the unchanged original declaration, and empty construction/move executes.
This establishes the tested host boundary, not a new cross-compiler binary ABI
promise. Existing Package and Session C++ fixtures cover admission, malformed
metadata and allocator/fallback/state semantics after the split. No original game
assets are added to the commit, and no full-game or native Windows build is claimed.

The resource build-input/receipt set and source/player staging inventories include
the new required header; a current source bundle must not omit it. The previous
public include remains usable, so callers can migrate includes incrementally.
