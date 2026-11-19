# Original VU clipping is a hardware guardband

The standard model path supplies the VU programs with a GS coordinate
guardband of approximately **2048 ± 2047.5 pixels**. It does not supply the
640-pixel visible viewport. This guardband already contains the extra horizontal
region of the native 16:9 view, whose half-width is about 426.67 source pixels.
Widescreen therefore preserves the original VU CLIP, ADC, registers, data
memory, and GIF output. There is no native VU clip override or recovery-message
path in the production renderer.

The earlier CPU model visibility test is different: it rejects against the
actual 640 × 448 viewport. Its native render admission belongs at that CPU
decision, before the original model render path runs. Changing the VU guardband
would not recover a model that this earlier test has already rejected.

## Source identity

This audit uses the original 9,974,324-byte retail ELF with SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Addresses below are EE virtual addresses unless labelled as VU PCs. Game bytes,
extracted microprograms, and generated game code are read locally. This audit
adds no extracted game data or generated game code to the repository.

## Camera to VU qword 30

The model camera is the global object at `0x00C26870`. In camera routine
`0x0012C8B8`, the arithmetic at `0x0012C914..0x0012C970` derives the following
vector from near and far depth at camera offsets 452 and 456:

| Camera offset | Common offset | Original value |
| --- | --- | --- |
| 464 | 224 | `(far - near) / 4095` |
| 468 | 228 | `(far - near) / 4095` |
| 472 | 232 | `(far + near) * 0.5` |
| 476 | 236 | `(far - near) * 0.5` |

The original constants are `4095.0f` at `0x00A76EA0` and `0.5f` at
`0x00A76EA4`. For ordinary positive `far - near`, the horizontal and vertical
half-extents are `W / X` and `W / Y`: approximately 2047.5 after normal floating
rounding. A degenerate or exceptional camera input is not evidence for a
different intended viewport.

The common-block and upload chain is explicit in the original source:

| Original source | Verified relationship |
| --- | --- |
| `0x0014F2A4..0x0014F2AC` | Resolves the model resource's common block through `0x0033BAA8` and stores it at `model + 20`. |
| `0x0014FA14..0x0014FA28` | Calls the 16-byte copy helper `0x00341EF0` with destination `[model + 20] + 224` and source `0x00C26A40`, which is `camera + 464`. |
| `0x00336134..0x0033613C` | The standard microprogram callback `0x003360D0` resolves the same common block through `0x0033BAA8`. |
| `0x00336258..0x00336260` | Builds the common upload chain through `0x00335F60` and stores its handle at callback state offset 44. |
| `0x00335F74..0x00335F88` | Calls `0x0032EDB8(16, common, 52)`: destination VU qword 16, source common pointer, 52 source qwords. |
| `0x0032D158..0x0032D1B0` | SDK initialization sets the format at `0x008BE348` to 12 (`V4_32`), disables IRQ, and selects the default vector count. |
| `0x0032EED0..0x0032EF40` | The non-TOP builder writes DMA REF `0x30000034`, the common source pointer, STCYCL `0x01000101`, and UNPACK `0x6C340010`. |
| Callback mode 3 at `0x00336310` | Dispatches the selected microprogram and the saved common upload chain through the original DMA CALL builder `0x0032D230`. |

`0x6C340010` is an absolute V4_32 UNPACK of 52 vectors at qword 16. Consequently,
common offset 224 is source qword 14 and reaches **VU data qword 30**. The SDK
also contains a TOP-relative builder branch; the audit above identifies the
standard initialized, non-TOP common chain. It does not assume that arbitrary
callers or later format changes use the same chain.

For example, `near = 0` and `far = 4095` produce the exactly representable
vector `(1, 1, 2047.5, 2047.5)`. This describes the GS guardband, including a
vertex 350 source pixels right of the center: GS X = 2398, or source image
X = 670. That point is outside the old 4:3 viewport but inside a 16:9 view.
The standard VU clipping already permits that coordinate.

## Microprogram inventory and limits

All twelve upload packets below are present in the ELF. The first eleven are
the standard bank listed at `0x00592D40` and installed by the game at
`0x0014F228`. The last packet has a separate reference at `0x008BE6B0`; its
microcode has the same qword-30 input convention, but the separate uploader
binding has not been established by this audit.

| Upload packet | Code bytes | CLIP instructions | Bound VF / scale VF | q30 ZW load / XY load, VU PC |
| --- | ---: | ---: | --- | --- |
| `0x003DF5A0` | 1,392 | 0 | — | — |
| `0x003DFB20` | 3,080 | 8 | 10 / 11 | `0x0088` / `0x0090` |
| `0x003E0740` | 2,200 | 7 | 8 / 9 | `0x0098` / `0x00A8` |
| `0x003E0FF0` | 1,936 | 1 | 7 / 8 | `0x0108` / `0x0110` |
| `0x003E1790` | 6,792 | 7 | 9 / 10 | `0x0108` / `0x0110` |
| `0x003E3240` | 1,904 | 0 | — | — |
| `0x003E39C0` | 1,984 | 7 | 8 / 9 | `0x0098` / `0x00A8` |
| `0x003E4190` | 1,568 | 5 | 6 / 7 | `0x0098` / `0x0090` |
| `0x003E47C0` | 1,568 | 5 | 6 / 7 | `0x0098` / `0x0090` |
| `0x003E4DF0` | 2,000 | 7 | 8 / 9 | `0x0098` / `0x0090` |
| `0x003E55D0` | 1,568 | 5 | 6 / 7 | `0x0098` / `0x0090` |
| `0x003E64B0` | 2,152 | 5 | 8 / 9 | `0x0088` / `0x0090` |

Every CLIP-bearing program loads its bound W and X scale from qword 30. The
subsequent source code does not overwrite those lanes. In `0x003E0FF0`, the
initializer sets the screen center to 2048 at VU PC `0x01E0`; CLIP at `0x0480`
feeds FCAND at `0x04A0` and an ADC-word store at `0x04B0`. This is a guardband
decision. It does not provide a reason to replace the clip equation for a
wider visible viewport.

The other nine CLIP-bearing programs retain all their original behavior.
They use different clip histories and scalar combinations, sometimes including
backface/MAC terms. A source dataflow audit found their clip-dependent results
feeding output ISW.W operations, but this is not a complete proof of every
possible geometry input or runtime job. None is registered for an override.
The shared standard-bank input explains why widening that bank's VU clip
bound would address the wrong boundary. The separate `0x003E64B0` upload path
and nonstandard common inputs remain outside the established binding.

## CPU guardband and CPU visible viewport are different

The SDK's HiPClip callback `0x0033C190` calls `0x0033BDF8..0x0033C018` in mode 2.
It uses the same common block and computes bounds:

- X: `2048 ± common[236] / common[224]`;
- Y: `2048 ± common[236] / common[228]`;
- Z: `common[232] ± common[236]`.

It writes a rejection bit at offset 8 of each 144-byte micro record. With the
camera vector above, this is another guardband test. Its existence does not
justify expanding it to recover objects outside the visible viewport.

The earlier model test `0x0014F4BC..0x0014F7C4`, called from `0x0014FCE4` and
`0x0015018C`, projects eight model bounds and compares them with table
`0x00592DA0`. The table is `(27648, 29184)..(37888, 36352)` in packed GS units,
which is a 640 × 448 visible rectangle. This is the relevant early model
viewport rejection. Native admission at this boundary still requires its own
render-call and state-ownership proof; the VU source audit does not substitute
for that proof or for scene validation with game assets.

## Reproducing the private source audit

Run the standalone source audit with the original ELF stored locally:

```sh
AT1_ELF=/path/to/original.elf python3 -m pytest -q tests/test_native_vu_source_audit.py
```

Without `AT1_ELF`, its three tests explicitly skip. With the pinned ELF, the
three tests pass. They evaluate bounded blocks of the original camera
arithmetic, copy, format initialization, and DMA/VIF writer; reconstruct the
twelve private MPG uploads; and check CLIP counts, qword-30 inputs, and the
unchanged bound-W / scale-X lanes. Unsupported EE instructions in the evaluated
blocks or unexpected MPG upload formats fail the audit. The evaluator never executes an external game
process, prints source bytes, or writes extracted code to the repository.

A retired prototype had separately passed 424 host checks and 135 paired
executions of the original `0x003E0FF0` program, including ASan/UBSan runs and
byte-for-byte comparisons of registers and VU data memory. Those controlled
tests established the prototype's state-preservation behavior. They did not
establish that a real scene supplied a 320-pixel VU clip extent. Following the
source-input proof above, the unnecessary observer and transport machinery was
removed; those experiments remain in git history rather than the runtime.
