# Historical high-level caption consumer fail-closed

The historical high-level native menu/battle caption interception remains disabled.
A separate certified downstream route is described in [native-caption-packet-consumer.md](native-caption-packet-consumer.md).
Explicit `PS2_AT1_NATIVE_LABELS`, `PS2_AT1_NATIVE_BATTLE_COMMANDS` and
`PS2_AT1_NATIVE_BATTLE_NAMES` cannot override this gate. The original game draw
runs instead. Catalog/font generation and native PC Settings/keycaps are not
removed or changed. This temporarily reduces native caption coverage; it is
not a new visual fix or a claim that battle typography has been accepted.

Source inspection found three concrete contract gaps:

* Skipping `114a28 -> 1147e8` also skips texture preparation and residency
  accounting (`10d954 -> 10d908` writes usage markers and advances an eviction
  counter), even for already-resident textures.
* The omitted sprite writes PRIM/TEX0/RGBAQ/UV/XYZ2 and affects vertex/CLUT state.
  The caption Canvas did not preserve this poststate or inherit alpha/depth
  admission. Reusing the untextured keycap tail does not fix it.
* The upper hook requests an extra `10694c` DMA flush/yield. Existing host scopes
  and save-state assumptions must not gain an unverified suspension boundary.

The gate returns original-fallback before catalog loading, guest reads, native
submission or a flush request. The focused regression enables both battle
flags and supplies invalid guest pointers; CPU and all RAM remain unchanged,
no submit occurs, and both published seams return zero under ASan/UBSan.
Historical acceptance fixtures now expect fallback while the gate is closed.

Re-enable only through a separately validated downstream consumer after the
original resource preparation, with exact packet ordering, compatible GS
state, no added yield, and original fallback on an unsupported contract.
