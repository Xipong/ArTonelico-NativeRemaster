# PR16 follow-up validation

Date: 2026-11-20. The follow-up started from PR head
`64d59ef29a74e47c75487a285d1000d96fd98158` and retained the concurrent
`aec032494b2935ceaff401d5d6ebe4af00a14e8f` fixture corrections.

## Corrected QA regressions

`tools/probe_portable.py` now accepts CRLF in the actual surface-presentation
log line. The byte-oriented log reader preserves Windows line endings; the
previous expression consequently rejected a valid requested present mode and
frame-latency hint. The probe also derives its default text language from the
launcher's actual dry-run plan, including an INI-selected translation. An
explicit language request still has to match the executed configuration.

Eight behavioral scenarios exercise the probe's real `main()`, owned binary
log reader, report, and exit status with a controlled Windows launch boundary.
The original implementation failed two of these scenarios. All 50 probe tests
pass after the correction. These checks do not launch a Windows game.

The presentation fixture now matches `OwnedMidpointRepeat`'s private binding.
Its obsolete sixth initializer field prevented compilation. The fixture now
checks both zero-based private field offsets and restoration of both offsets
when the pending original picture is presented. The exact production
ownership/deadline slice passes 62 checks with controlled WGPU outcomes.

## PC Settings text publication

The real wide-EVD consumer exposed a C++20 build failure: Clang 19 with
libstdc++ 14 rejects the deprecated free `atomic_load` / `atomic_store`
operations on `shared_ptr` under `-Werror`. Both copies of
`at1_system_menu.cpp` now protect the published immutable text catalog with
one dedicated mutex. The pinned Windows LLVM-MinGW/libc++ toolchain does not
provide the C++20 `atomic<shared_ptr>` specialization, so it is not a portable
replacement here.

Catalog construction and destruction run outside the lock. Drawing takes a
shared snapshot under the lock and holds it for the full draw; rasterizer
callbacks execute after unlocking. An empty catalog still clears publication.
The mirrored sources match byte-for-byte. The actual wide-EVD keyboard
consumer and PC mouse row consumer both pass with Clang 19, C++20 and
`-Wall -Wextra -Werror`; the latter executes 729 checks. No warnings were
suppressed and no Windows PE build was performed for this correction.

## Native-only build and archive fixtures

The old native-slice fixtures still used retired optional `--*-hooks`
switches and external GS/launcher sidecars. They now exercise the complete
mandatory native profile in both fresh and cache-patch modes, require all
14 producers in order, and check that a patch reuses and rebuilds units.

Export fixtures bind every real producer receipt to the same final composed
tree and include its actual transitive runtime headers. Missing-file,
source-drift and resource-hook mutations still have to fail. Two HSE SOURCE
expectations now require the exact inventory/content guard that detects the
mutation first; production validators were not relaxed.

The complete native-slice module passes 50 cases and skips one historical
cache case. That case needs the frozen v16i Windows archive, build receipt
and matching runtime inputs; a fresh retail translation is not a substitute.
The HSE archive module has 17 cases covered by successful executions: 16
passed in the full run, and the remaining SOURCE case passes after updating
its obsolete error expectation. The original failed report is retained.

After integrating the final SystemMenu sources, all five selected receipt
and archive cases pass again: strict generated-tree validation, SOURCE and
PLAYER slice exports, and both HSE archive variants. This run recomposes all
14 stages, confirms `source_unchanged=true`, and binds the final UI receipt
to the SystemMenu SHA-256 listed below. Windows compilation/linking remains
an explicit fixture boundary in these build/export tests.

## Battle packets through the real software transport

The HSE observer is now exercised by `tests/test_native_packet_transport.py`
through production DMA delivery, PATH3 masking, the GIF parser, and the EE/VU/
render queues. Eight selected boundary cases compare observation enabled and
disabled, including both scratch banks, equal neighboring packets, source
overwrite before consumption, a partial IMAGE predecessor, reset, ABA writes,
and an unsupported DMA mode. The complete transport fixture passes 3,343
checks across 472 cases under ASan/UBSan.

A matching DMA receipt can still describe bytes consumed as IMAGE payload.
The fixture verifies register order and queued ownership while requiring
`gif_identity_proven=false` and `gpu_identity_proven=false`. It does not enable
interpolation or authenticate a retail battle's GPU result. See
[native-scene-capture.md](native-scene-capture.md) for that boundary.

## Executed rendering and source checks

| Check | Result and scope |
| --- | --- |
| Native UI and CT24 | 180 scenarios at each scale 1–6: 1,080 scenarios, zero mismatches and zero API errors. CT24 arena/cache checks preserve exact RGB and destination alpha. |
| Scene source-over | The three overbright cases match the integer oracle exactly at 640×448, 2560×1440 and clipped 1365×767. The ordinary alpha-128 hardware path uses no snapshots; 309 pixels differ from the integer oracle by at most one LSB, within the existing runner's tolerance. |
| Whole-frame FMV GPU fixture | The full fixture, production GPU sources and shaders compile and link against the pinned WGPU ABI. Movie pixel replay requires the actual SFD input and was not executed here. |
| Fresh retail EE translation | The seven canonical translator sources build and generate 178 C++ files with production bootstrap entries. Resource source bindings validate successfully. |
| Retail source/AOT checks | The initial explicit-input run passed 23 cases and skipped three across HSE instrumentation, all-stage composition, resource hook inventory, scene capture and wide-EVD selection. The skipped wide-EVD consumer subsequently passed with the PC Settings correction; the two historical-fixture skips remain. |
| Relocated SOURCE package | The actual 14-stage composition is exported and extracted into a path containing spaces. Relocated name/resource/texture-label APIs pass with imports from the extracted tools only. |
| FMV AOT → GIF → GS | The strict ELF and five-unit hashes match. All three execution modes (`whole-qa`, `player`, `original`) pass using Clang 19.1.7. This is CPU integration with the original IMAGE/draw producers and production GIF/GS. |
| Local translator cache | The real Clang/CMake/Ninja integration passes: cold build, object reuse after moving the checkout, selective rebuild after a header change with backdated mtime, preservation of the previous executable after a failed build, and cache invalidation when compiler-launcher bytes change. |
| Locale CLUT observation | The exact committed 42-file DDS inventory is restored and the focused locale-observation check passes. The first selected-suite attempt had only 30 files available and failed its inventory assertion; the assertion was retained. |

The selected portable sweep covered 25 modules and 374 cases. Its original
report remains **349 passed, 24 skipped, one failed**. The sole failure was
the incomplete locale DDS checkout described above; the focused repeat
passes after restoring the exact committed blobs. This establishes 350
passing cases across that sweep and its repeat, not a single clean run of
the entire repository. Within the sweep, all 90 packaging tests passed in
one continuous run of about 584 seconds.

Subsequent explicit-input runs resolved the sweep's skipped all-stage
composition (10 cases), relocated SOURCE delivery, FMV AOT/GIF, wide-EVD and
local-translator cache checks: 14 of the 24 original skips. Their results
are reported separately above; the original skip counts are not rewritten.
The remaining ten cases were not executed in this sweep: four additional
build integrations, one movie-strip source check, two System-page consumers
and three title-backdrop checks. This is a selected validation record, not a
claim that every repository test passed.

The GPU execution above uses **Linux offscreen Vulkan/Lavapipe**, llvmpipe
LLVM 19.1.7 and Mesa 25.0.7, with WGPU Native **29.0.1.1**. Both C API headers
match the repository's pinned header hashes. The checked production sources
and retail input have these bindings:

| Input | SHA-256 |
| --- | --- |
| `gpu.cpp` | `e265e0423d7bd7c8333774c9494f46d7f02f466358d2c802d2e0418af79977b5` |
| `gs.wgsl` | `7c031c790692448cbba3bcec1225146a1c17a54dad5c10b96a8211afe6841447` |
| Both `at1_system_menu.cpp` mirrors | `ec913fcec82b02a2195e0c9c0f2cdb661861b4548cc43c8a2a42d549196c872a` |
| Retail ELF | `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15` |

The fresh generated units and the complete composed tree remain external test
inputs. No generated retail code, game data, saves or raw QA archives are added
by this follow-up.

## Runtime checks still requiring the game environment

The retained route stopped in Viola at 36,000 refreshes. It did not establish
arrival in Nemo or publication of the first Nemo line; the strict marker and
its publication criteria remain intact. See [qa-ru-nemo-route.md](qa-ru-nemo-route.md).

The previous DX12 device-loss report still needs a reproduction on the target
Windows driver and GPU. Linux offscreen results do not establish its cause or
resolution. This follow-up reports no new game FPS, RX 6800 XT performance,
complete Windows PLAYER build, or completed gameplay route.
