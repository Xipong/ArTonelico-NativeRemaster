# IPU register dispatch

Imported from MIT-licensed ps2-native-recomp commit
[8757d73c](https://github.com/exoteric33/ps2-native-recomp/commit/8757d73c).
Copyright and MIT terms remain in `upstream/runtime/LICENSE`.

Direct 32/64-bit IPU register accesses now reach the decoder before the generic
RAM/mirror/device routing. Mirrored IPU accesses share the same helpers. A paired
64-bit read performs the existing low/high 32-bit reads through one IPU call.
Writes remain low word then high word; `hw::g_slow_seq` advances once per access.
The existing 32-bit alignment/byte shifts and 64-bit range boundary are retained.

This imports only IPU routing. The general RAM-store shortcut from upstream is
NOT imported because this port adds scratch/scene provenance invalidation there.
No provenance hooks, native graphics capture or watchpoint paths are removed.

`python tests/test_ipu_register_dispatch.py` compiles extracted production routing
and compares it against the old paths using instrumented RAM/device sinks:
2,368 cases cover every byte around the IPU window, direct and mirrored registers,
32/64-bit reads/writes, watchpoints, RAM, INTC and unmapped addresses. Return values,
ordered read/write events and access counts match. The test uses production
physical address translation. GCC and Clang pass; production memory.cpp/ipu.cpp
pass syntax checks. No full game build or playback/performance claim.
