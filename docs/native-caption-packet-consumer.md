> Safety update: this packet hook is now fail-closed. The preparation-only
> differential below did not cover the later original `10694c` flush: removing
> the only packet also skips DMA submission and the packet-bank transition.
> Explicit caption flags cannot enable this unsafe path. Original sprite packets
> remain intact until a complete flush-equivalent consumer is verified. The
> historical accepted-canvas result below is not a claim of safe current admission.

# Downstream native caption packet consumer

The historical high-level `118b58`/`116690` hooks remain fail-closed. A new
`114a04` hook runs only after the original `1147e8` has performed resource
preparation, residency accounting, any original capacity flush and the complete
sprite packet construction. No native pending pointer or extra flush/yield is
introduced. The original epilogues and temporary sprite-field restoration run.

The consumer authenticates the original wrapper stack, widget/source catalog,
actual packet shape and single-packet context. It currently accepts canonical
RAM packets only, with no preceding queued packet, unchanged projected geometry
and CLD0. Other states, scratchpad packets, changed widescreen geometry and
renderer refusals retain the original sprite. These restrictions intentionally
limit coverage. A matching catalog or battle opt-in alone never bypasses them.

Only after synchronous renderer acceptance are the last packet's context pointer
and count rolled back. CPU registers, budget, resource writes and packet bytes
remain as produced by actual AOT. The renderer copies the native pixels and
retires the actual source TEX0/RGBAQ/UV/XYZ state, including Q, vertex queue and
write/primitive counters. The source PRIM is 0x156; retirement does not rasterize
a second sprite. CLD0 and exact current TEX0 avoid reordering a palette load
across the replacement draw. Unsupported alpha/depth/mask states fail closed.

## Checks

* Production `instrument_packet` against the exact current widescreen-wrapped
  AOT body: inverse transformation is byte-exact, repeated application refused.
* Actual retail `1147e8`, `10d954` and `10d908` differential with the supplied
  caption catalog: 835 checks, 156 cases, all 26 battle command/name rows admitted
  in the certified setup. Full CPU/budget and RAM match, apart from the intended
  consumed packet pointer/count. Pending prefix, CLD1, low budget, shifted wide
  projection and renderer rejection stay original. Projection and native submit
  are controlled boundaries; original residency accounting is actually executed.
* Actual GIF parser/GS register/vertex/CLUT owners: 7198 checks, 1024 randomized
  full-state comparisons, exact counters and no duplicate rasterization.
* Existing keycap GS retirement: 8458 checks. Strict ASan/UBSan for these gates.

These are bounded CPU contracts, not a live battle, Windows PLAYER acceptance
or measured GPU/FPS result. The existing native pixel shader is unchanged.
The earlier quarantine remains effective for old generated binaries; regenerate
with the current producer to obtain the new downstream hook.
