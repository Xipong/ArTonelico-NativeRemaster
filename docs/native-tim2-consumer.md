# Actual TIM2 consumer CPU boundary

This fixture executes the existing generic texture wrapper `0x10CAA8` with the
AT_BATTLE filename at descriptor+40. It executes the current resource
instrumenter's actual `0x102298` output, original guest allocator `0x100388`,
TIM2 consumer `0x10D520`, real indexed palette/image handlers `0x109E94` and
`0x10A234`, and original packet builder `0x33E018`. Caller flags remain 3 and
the original 256-color palette is retained. This is not the GSE wrapper
`0x12A9F0`; that separate format must not be used as a TIM2 acceptance test.

The edited package is produced from the private native disc and an independently
validated original-AOT decoder reference, then passed through the existing
edit/rebind producer. Its actual generated compiled manifest is used by the
fixture. All original input files are preserved. Every raw source file is
checked against the supplied qualified original-decoder proof; the current
resource transform validates its own source/profile and emits the executed
loader. Exact executed source excerpt hashes are recorded separately.

Assertions observe the wrapper's real loader arguments, byte range and output
size; TIM2 ready/owning payload, dimensions and PSM interpretation; image/CLUT
source pointers and bytes; and both deferred transfer register descriptors.
They also observe actual allocation/free calls, callee-saved registers, stack,
interrupt/heap-lock restoration and empty pending state. An explicit depth-limit
unwind leaves one real pending allocation, rejects reconfiguration, then resumes
through the original allocator and consumer. The source owner destructor
`0x10D0B0` clears its fields and frees that allocation using `0x1003C0`.
Missing package, an original package under the edited compiled binding, and
corrupted package bytes follow the existing instrumented loader/cache/LZR path, including its current
native token-decoding seam.

## Deliberately controlled boundaries

The fixture supplies a small initialized malloc arena and a texture descriptor
at the existing table slot 785. These are controlled inputs, not a claim that
the battle scene initialized them. The arena/cache-range globals, including
`0xACD668`, are zero in this tested initialized-heap configuration. The alternate
borrowed-buffer/copy branch is not covered by this case. Actual ELF code/data
are loaded, but a game boot/scene initializer is not executed.

Original fallback uses an explicitly supplied, bounded original battle FP at
the existing cache/IO boundary. No synthetic TIM2 consumer or allocator replaces
the original bodies. Hardware interrupt toggling and preempt policy are
controlled; unselected dispatch/call/breakpoint/memory edges throw. Integer
CPU/memory/MMI headers and exact runtime helpers are used without pulling an
unrelated Clang-only VU header into the portable compiler.

The consumer creates deferred image/CLUT packets; these are not submitted to a
GPU. Packet checks do not establish visibility, original scene reachability,
raster fidelity or Windows execution. No proprietary assets or generated
retail source are repository files. No runtime code changes are needed if this
integration gate passes.
