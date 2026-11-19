# Authenticated VU visibility receipts

The native renderer can receive a separate permission to draw an original
ADC-suppressed triangle. The source VU state, clip flag pipeline, VU data memory,
and GIF bytes retain their original values. This is a narrowly authenticated
render decision, with a separate native-only GPU destination.

The current producer recognizes one retail microprogram. That is a statement
about the verified observer registry, **not a claim that this program is the
game's active widescreen bottleneck**. A synthetic execution proves the producer
contract; actual scene coverage also depends on the game's VIF inputs and its
earlier CPU visibility decisions.

## Source identity and decision

The private retail ELF used for verification has SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Its upload packet at EE address `0x003E0FF0` contains 1,936 bytes of VU1 code.
Those code bytes have SHA-256
`8a59f2538101ad7b8b1c2f1990e73285a539bc1a82850bc22c6754424186463e`.
The production registry authenticates the complete loaded program, rather than
an initialization key shared by several SDK variants.

The admitted entry points are `0x0220` and `0x0780`. The relevant source sequence
is CLIP at `0x0480`, FCAND with mask `0x3FFFF` at `0x04A0`, addition of 32767 at
`0x04A8`, and ISW.W at `0x04B0`. XGKICK occurs at `0x0768`. The clip result feeds
the ADC word; it does not change the control flow or generate intersection
vertices in this program.

The host observer computes an additional clip history with X multiplied by
3/4. It preserves the source Y and Z tests. It does not install the additional
history into VU registers or the source flag pipeline. The actual original ADC
store must equal the value independently expected from the original clip
history. Only an original ADC-one vertex whose native decision is ADC-zero can
receive permission.

The renderer only admits the original full scene viewport. The producer proves
that relationship with both `vf7.x == 2048` and
`fp::mul(abs(vf8.x), 320.0f) == vf7.w`, with a positive finite normal W and finite
normal nonzero X scale. This equality allows equivalent scaled clip equations;
it refuses custom viewports and hardware guardbands. Exceptional source XYZ
values are refused. The final GPU admission also verifies its own scene,
viewport, and XYOFFSET requirements.

The initializer overwrites `vf7.xy` with 2048 at VU PC `0x01E0`. Its clip scale
and bound come from VU data qword 30: XY is loaded into `vf8.xy`, and ZW into
`vf7.zw`, at PCs `0x0110` and `0x0108`. Identifying the real VIF data that reaches
qword 30 remains necessary when measuring production scene coverage. In
particular, a guardband greater than the wide visible region does not need a
widescreen change.

If the game's actual inputs consistently describe such a guardband, the strict
viewport predicate will never issue a receipt for this program. The controlled
tests below do not establish that a qualifying 320-pixel clip input occurs in a
real scene. The earlier CPU model viewport rejection is a separate visibility
boundary and must be handled independently.

## Binding a permission to the original geometry

An authenticated program alone is insufficient: its input also supplies GIF
tags. The sender therefore verifies the complete assembled vertex sequence.

- Every source SQ and ISW is observed before the original write. A write to a
  previously certified qword invalidates its receipt, including a write that
  restores identical bytes.
- The observer records each original ISW.W result and its complete source
  qword. Full X and Y words must fit in 16 bits; GS narrowing must not turn an
  originally discarded overflow or negative coordinate into visible geometry.
- The packet may have state-only A+D setup tags. Such setup cannot contain
  XYZF2, XYZ2, XYZF3, or XYZ3 writes.
- The vertex tag must be a single final EOP/PRE PACKED tag with three registers
  in ST/RGBAQ/XYZ2 order (`REGS=0x512`), with triangle-list or triangle-strip
  assembly. Every XYZ qword, including the unmarked first two, must match the
  next certified store in execution order. All store records must be consumed.
- Triangle fans are refused because their anchor differs from the latest
  three vertices used by FCAND. XYZF2 is refused because the source's complete
  ADC-word store also changes the packed fog bits.
- The first two observed vertices cannot receive a recovery permission. An
  accepted packet owns a complete immutable copy of the original bytes and a
  permission array indexed by original qword offset.

The message has a monotonic serial and a positive reset epoch. Reset and state
loading retire sender state; serials remain monotonic. The consumer independently
checks framing, qword bounds, original ADC witnesses, replay ordering, and its
own GS primitive ownership. Invalid metadata falls back to exactly the original
transfer. A permission never changes canonical VRAM writes or guest bytes.

## Other programs in this ELF

The ELF contains all of the following loaded VU1 programs; external game assets
are not required to inspect their code. The first eleven are in the standard
upload table at `0x00592D40`; `0x003E64B0` is an additional upload packet.

| Upload packet | Loaded code bytes | CLIP instructions | Clip-dependent ISW.W sites | Current producer |
| --- | ---: | ---: | ---: | --- |
| `0x003DF5A0` | 1,392 | 0 | 0 | No CLIP decision to replace |
| `0x003DFB20` | 3,080 | 8 | 7 | Not registered |
| `0x003E0740` | 2,200 | 7 | 6 | Not registered |
| `0x003E0FF0` | 1,936 | 1 | 1 | Verified under the guards above |
| `0x003E1790` | 6,792 | 7 | 6 | Not registered |
| `0x003E3240` | 1,904 | 0 | 0 | No CLIP decision to replace |
| `0x003E39C0` | 1,984 | 7 | 6 | Not registered |
| `0x003E4190` | 1,568 | 5 | 4 | Not registered |
| `0x003E47C0` | 1,568 | 5 | 4 | Not registered |
| `0x003E4DF0` | 2,000 | 7 | 6 | Not registered |
| `0x003E55D0` | 1,568 | 5 | 4 | Not registered |
| `0x003E64B0` | 2,152 | 5 | 4 | Not registered |

A conservative scalar dataflow audit of the ten CLIP programs found FCAND
results flowing to output ISW.W operations, without a dependent branch, memory
address, or vector-geometry consumer. This supports an ADC-based design; it is
not a complete certificate for the other nine programs. They combine masks of
one, two, and three clip records through 31–45 scalar operations, including
backface/MAC terms in some variants. Each requires its own source-input,
pipeline-history, geometry-order, and non-clip-term proof before registration.
First establish whether its real input describes the visible viewport at all.

## Reproducible verification

`tests/test_native_vu_visibility.py` always builds and runs the asset-free CPU
receipt checks. With local `AT1_ELF` and `AT1_VURECOMP`, it verifies the full ELF
and program hashes, reconstructs a private VU recording, runs the current
vurecomp, and executes the generated retail draw routine. Use a compatible
Clang C++20 compiler in `CXX` for this generated-code stage. The driver keeps
source bytes, generated code, and compiler output in its private temporary
directory and does not commit or print them.

The verified producer revision passes 424 CPU checks with the private ELF and
135 checks through generated retail VU code. The latter executes the same
original program with observers disabled and enabled, comparing every VU
register byte and all 16 KiB of VU data memory. It includes left and right fringe
cases, source Y/depth rejection, malformed input tags, reordered or missing
witnesses, fog-layout rejection, custom clip extents, packed-coordinate wrap,
and equivalent scaled full-viewport equations. Both stages also pass under
ASan and UBSan. These are controlled source-program inputs, not gameplay
captures or evidence that every scene has been exercised.
