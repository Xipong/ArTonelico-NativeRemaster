# Native direct bank-8 Shape cutover

The production native profile now submits one bounded HiP Shape family to the
native `MeshDraw` renderer. The old raster kicks for an accepted source-owned
CALL are retired. This is a partial model migration: it does not establish that
all model banks, all HiP layouts, or the campaign use this admitted family.

## Source owner and order

`instrument_native_model_author_units.py` authenticates the pinned ELF and the
modified AOT spans. Its `at1-source-hip-author-v2` composition is after
`authored_effect` and before `texture_label` in `build_windows.NATIVE_TRANSFORMS`.
The ordinary `at1-native-pc-v1` build requires that receipt; private model preview
remains an explicit qualification profile.

SOURCE/PLAYER export also binds the model script, receipt and exact unit roster.
The archive verifier advances the authenticated authored-effect → model →
texture-label chain and refuses a missing stage or changed before/after hash,
even when outer archive hashes were recomputed. The isolated SOURCE rebuild
uses the same snapshot/apply entrypoints and preserves binding sidecars only
after the final transform.

The loader owner binds the original raw Shape resource before relocation and
retains its original resource/object lifetime. During the uncached Shape writer
at `0x337DA0`, native geometry is authored from that resource, the current common
camera, each visible bone's world matrix, and the active Micro state. The hook
after the mesh CALL (`0x337EBC`) does not skip either SDK writer:

- `0x32EDB8` still writes the matrix REF and its VIF commands.
- `0x32EF80` still writes the mesh CALL.
- The original flush, PRMODECONT restoration, RET and outer queue CALL at
  `0x32E538` still execute with their original RAM/register/queue effects.

At `0x337F40` the completed outer CALL is bound to immutable native geometry and
a bounded snapshot of its closed inner chain. Channel 1 publishes the native
work only when it executes that exact outer CALL. Tag and payload changes,
unsupported DMA control state, interruption, stale layout or queue refusal
leave the original rendering in charge.

The VU relay forwards the begin/end/cancel markers in the same bus order. A
pending VU program, partial VIF command, stalled VIF or held GIF stream blocks
replacement. The source's final FLUSH precedes the end marker.

The render consumer temporarily retains the interval's original GIF bytes. It
checks that every original position and color equals the geometry already
authored from the HiP source. GIF data is a differential guard, not the native
geometry producer. Only after the real native target owner accepts the whole
job does the consumer set the packed XYZF ADC bits and replay the packets.
Those writes retain GS registers, FIFO and primitive assembly state while producing no old
raster kicks. On any refusal or cancellation it replays the exact original
bytes before processing the following work.

### Qmap metadata and lifetime barriers

The post-main queue retains separate `kQmapSides` and `kNativeModel` types.
Publishing a model marker closes an unpublished empty Qmap frontier on the EE
thread, as the existing DMA/VIF/GIF submissions do. VU/render forwarding does
not touch the newer EE-owned frontier. A refused nonblocking marker publication
leaves that frontier unchanged.

Side-only Qmap metadata contains no original GIF packet to replay. While a
native model capture is active, `qmap_side_only_ready()` refuses it before the
model collector or another original-stream observer can see it. This preserves
the pending model interval. A genuine foreign GIF packet instead cancels the
model replacement and drains its original prefix before that foreign packet.
Qmap metadata before or after the model interval still reaches its ordinary
consumer.

The production CMake profile enables `AT1_NATIVE_MODEL_CUTOVER` together for the
source ingress, DMAC publisher, VU relay in `system.cpp`, and GS consumer. VIF's
boundary query is an unconditional shared function; it checks the pending,
stalled and deferred-program state of the active EE or VU owner. The private
qualification profile selects `AT1_NATIVE_MODEL_SHADOW` instead.

Bindings and pending geometry remain host-owned. Resource retirement removes
unsubmitted CALL bindings; an already submitted job owns its copied geometry
and chain bytes. Channel stop, DMAC reset and state-load restoration publish
cancellation in bus order. Render reset, state, present and other foreign work
cancel any retained prefix before executing that work. Save/load serializes
the original machine state, with no native ticket, host pointer or resource
binding added to its format; load and boot revoke the source bindings.

## Admitted family

All of the following must hold; each refusal preserves the source path.

| Layer | Admission |
| --- | --- |
| Resource | Raw Shape mesh `0x30101`, id `0x1000001`; one untextured triangle-list submesh; descriptor `0x8000180b`; optional four-vector coefficient block; source position/color planes retained |
| Shape | Uncached writer only; mesh index zero; each visible bone has no material-selector CALL; at most 4,095 total vertices per accepted Shape job |
| Micro | Original callback `0x3360D0`; selected bank upload `0x3E4190` (bank 8); matching source header; unsupported bank flags refused |
| Vertex equation | Bank-8 camera × world composition, implicit position W=1, reciprocal W, VFT0I4 XY/Z and XYZF Z extraction; direct source vertex color with VFT0I0 truncation |
| Visibility | Finite input, positive valid W, no source guardband/ADC clipping; XY16 fits the source coordinate range; Z fits 16 bits |
| Triangle policy | Source alpha byte 128; constant quantized color and Z within each triangle; varying triangles remain with the original owner |
| Primitive | Triangle list; only IIP and ABE may vary; no texture, fog, AA, alternate context or FST |
| Target | CT24 with all RGB lanes writable; writable Z16S; enabled GEQUAL depth; full 640×448 source scissor and matching XYOFFSET |
| Material | No DATE, PABE, FBA or scan mask; clamp enabled; alpha test disabled or ALWAYS; source-over equation when ABE is enabled |
| Transport | Exact source-owned outer CALL; ordinary channel-1 source chain with TTE; no MFIFO or IRQ termination; matching source frame/layout and immutable inner bytes |

Bank 8 forwards its input color; it does not use bank 4's lighting equation.
The native kernel therefore does not borrow the private textured preview's
lighting, camera multiplication or small-near depth convention. It uses the
same arithmetic policy as the compiled source VU bodies. An early differential
test caught the distinct EE macro-mode rounding policy changing XY by 1/16
pixel; that policy is not used by the native kernel.

The native group uses the existing large-near `MeshDraw` consumer and
`raw Z / 65536` depth contract. No additional interpreter, guest register
machine, texture decoder at the GIF boundary, or alternate model renderer is
introduced.

## Evidence

`tests/test_native_model_direct.py` separates the source, transport and GPU
witnesses so a native builder cannot validate its own output:

| Witness | What it checks |
| --- | --- |
| Decoder/protocol CPU | Source layout refusals, guardband/W/Z/color limits, whole-job acceptance, exact fallback bytes, foreign work, stale stamps, bounded transport and cancellation |
| Pinned source VU | Extracts bank 8 from the SHA-256-pinned ELF, recompiles the original program privately, and compares 966 XY16/Z24/RGBA vertex results over nontrivial camera/world poses; stale pose and source ADC negative controls |
| Pinned Shape/SDK | Executes original and instrumented Shape plus the real matrix REF, mesh CALL, FLUSH and queue-finalization writers; compares all RAM, registers, PC and budget; two-bone order, visibility and lifetime controls |
| Production channel 1 | Runs the actual DMAC and queue bodies with a controlled VIF terminal; verifies CALL-position publication, pause/resume, CHCR stop, changed tags/payloads, TTE refusal and replay order |
| Production model/Qmap observer order | Executes the actual `render_pending` prefix, both admission boundaries, side-only consumer and real byte queue; six cases cover acceptance, target/source refusal, cancellation, blocked end and foreign GIF; interleaved metadata preserves the capture and following metadata remains deliverable |
| Production GIF/GS | Replays actual source VU output through the production GIF walker and GS primitive assembler: two old raster kicks become zero only after native acceptance; GS state is identical and refusal/cancellation retain both kicks |
| Production material gate | Executes the real render-admission function with 16 unsupported state controls and a refused target; unsupported material never reaches the target append |
| Vulkan | Actual `EffectRenderer` plus ordered capture; 2,007,040 exact RGBA/depth readbacks over six cases at 320×224, 640×448 and 960×672; preceding nearer geometry, following farther geometry and equal-depth ties; depth-write and ordering negative controls |

The Vulkan coverage oracle uses native PC sample centers. It is not a claim of
identical GS sampling at fractional edges or a lossless campaign comparison.
The source vertices and material/depth semantics are checked independently.
The Shape fixture controls allocation and constructs synthetic HiP input; the
DMA fixture controls its VIF terminal. Neither is presented as a retail model
asset or a full game run. Generated source and retail bytes remain outside Git.

Run the targeted checks with the pinned inputs already installed locally:

```sh
AT1_ELF=/absolute/path/to/boot.elf \
AT1_GENERATED=/absolute/path/to/raw-generated \
AT1_LINUX_WGPU_ROOT=/absolute/path/to/wgpu-sdk \
CXX=/absolute/path/to/clang++ \
ASAN_OPTIONS=detect_leaks=0 \
python -m pytest -q tests/test_native_model_direct.py tests/test_native_model_runtime_binding.py
```

The GPU test additionally needs a working Vulkan adapter/ICD. Source-dependent
checks skip explicitly when their pinned inputs are absent. The public CPU and
actual-DMAC cases need no retail input. `tests/test_build_windows.py` covers the
updated ordered transform/build publication path; its synthetic fixture does
not substitute for a Windows PLAYER build.

After merging the Qmap queue changes, all five targeted tests passed: actual
model DMAC, the production model/Qmap observer,
pinned VU plus production GIF/GS, and both tests in
`tests/test_qmap_side_transport.py`. The Qmap transport executable covered
343 scenarios and 14,599 assertions; the real ring decoded 8,525 quads and
checked model publication across EE/VU/render roles, including successful
`try_post` and refusal at a full ring. Clang 19 also accepted the complete
production GS, system, VIF, DMAC and queue translation units with the cutover
enabled. These checks reused the established source witnesses; they did not
add a new campaign or Vulkan run.

## Remaining model work

Other Micro banks, bank-4 lighting, textured/material-selector families,
varying per-triangle color/depth, multiple submesh layouts, cached Shape writers,
other depth/target modes, clipping families and unsupported DMA cases retain
the original raster owner. The current change does not delete VIF or VU
execution: their SDK/state effects and the admission witness still run even
for an accepted direct job. Removal of those producers needs its own complete
state/lifetime replacement.

This environment has the pinned boot ELF and raw AOT, but lacks the installed
`assets/RPK.BIN` containing retail HiP resources. There is therefore no evidence
that a particular campaign model meets this direct-family admission, and no
new Windows PLAYER or live-campaign acceptance run. Full GS retirement must
not be inferred from these bounded source and offscreen witnesses.
