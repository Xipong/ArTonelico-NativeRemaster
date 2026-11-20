# Owned HSE GPU midpoint: isolated sprite slice

The prior source-packet midpoint now has a distinct compute-command witness. Original B01 cel-0 draws at X=320, 321 and 322 are captured through the production GS compute compiler. Their texture/setup prefix and upload/cache commands are identical, but their raster tile lists and dispatch sizes are not: moving the actor can cross tile boundaries. Patching coordinates while reusing old bins is therefore not accepted.

`native/at1_owned_gpu_sprite_translation.hpp` provides bounded arithmetic for exactly thirteen already-owned scale-1 sprite records. It checks identical non-X fields, plain sprite kind, finite positive dimensions, unclipped 640x448 bounds, exact source 1/16-pixel X coordinates, and one common translation no larger than four pixels. Rotation, shear, changed state/UV/color/depth, clipping, unsupported flags, invalid time bounds and allocation failure return false without replacing output. Sampling uses bounded integer source-subpixel arithmetic; endpoints preserve their exact input records.

This helper does not infer actor/resource/camera identity, initial GPU state or presentation ownership. Those remain caller obligations. It is not wired to gameplay and is not a general compute-command editor.

## Actual isolated execution

The opt-in `tests/test_hse_gpu_midpoint.py` prepares the pinned original HSE/ELF/texture source fixtures, then captures three complete source draws. Its bounded private-capture reader requires one submission, the observed upload/CLUT/final-raster command family, unchanged resource/setup prefix, and compatible state parameters. A changed prefix is explicitly rejected. Only the thirteen native sprite records become interpolation inputs.

At the controlled midpoint the test copies the original captured commands, replaces their owned sprite records, and calls the actual production `tiles::build_now` to regenerate bins. It updates the isolated command's arena offsets and dispatch dimensions, then uses the existing `isolated_replay::Resources` context, with every shader binding privately owned. It never replays GIF into the live GS context to construct the extra frame.

Acceptance compares the isolated result byte-for-byte with the independently source-drawn original X=321 CPU and GPU images. Every live GPU binding is compared before/after and must remain unchanged. The original X=320 framebuffer must remain unchanged too, and a subsequent original fixed-command reraster must still MATCH. The OpenGL seam is test-only and the observed adapter is llvmpipe software; no physical GPU performance is claimed.

## What this does not solve

Initial resources, camera setup, actor lifetime and source timing are controlled fixture inputs. The source poses are deliberately placed test endpoints, not observed movement between live game frames. The isolated fixture has no game background or other actors. There is no demonstrated live occlusion/background ownership, suppression of the original actor, source-frame completion handoff, or presentation receipt for a new frame. Overlaying this image on an ordinary game frame would leave the original actor behind and cause ghosting; this checkpoint does not do that.

Defaults, source simulation, live presentation and saves are unchanged. The useful result is an executable, separately owned GPU midpoint with rebuilt coverage and proven source-image parity in a narrow scope, not a claim of finished high-refresh gameplay. Captures, GIF streams, textures and rendered images remain private; only authored helper/tests/docs are published.

This 13-sprite HSE fixture is separate from the later [source-bound single-sprite window repeat](native-scene-gpu-provenance.md#opt-in-window-repeat). Its placed poses do not qualify the window route or demonstrate a moving retail scene.

Two retail candidates have different missing proof. Viola EE 11060 has
visible walking and camera pan; the earlier 8490 probe had `begun=0`, so it
did not reach the `0x1B248C` producer. In the first battle, an action at
EE 28200 changes HSE actor state, but the visible body trace uses the
176-byte `0x1D573C → 0x1DB800 → 0x128728` route. The current single-sprite
GPU join accepts a 112-byte packet from return `0x1B5294`; it does not join
those HSE PATH3 packets. Do not loosen that size/caller guard to make a
midpoint appear. Bind two actually rendered poses to a qualified GPU
source and establish unchanged surroundings before permitting presentation.

The separate `BattleHsePacketObserver` now validates the CPU producer. On
pinned retail AOT with captured battle inputs, it witnessed 19 packets at
EE 28000 (cel 15) and 16 at EE 28204 (cel 17) after the accepted attack at
28200. All 19 pre-attack descriptors match an independent trace. A foreign
caller, altered GIF tag or projection, and intervening scratch writes are
refused even if the original bytes are restored. CPU, RAM and SPR are
byte-identical with the observer off. This is original CPU-slice execution,
not a live presentation test. The packet count changes across these cels,
so the witness does not authorize treating the two lists as a translation
pair. The next handoff is from the authenticated writers to the exact
ordered DMA copy with the appropriate reset and lifetime boundaries.
Receipt: `logs/agent-runs/at1-battle-hse-provenance-8e92fc815e3b4258b4bf38bc372d3ae0/kept/out/`.

## Consecutive retail triangle packets

`tests/test_battle_hse_midpoint.py` uses the two captured packets from
EE 30380 and 30381 (cel 10, part 14, same UV/material fields). The production
`kind=0` shapes are sampled half-way, tile lists rebuilt by `tiles::build_now`,
and the result executed on independent `isolated_replay` resources. No
blending of rendered endpoint images is used.

At 640×448 the output matched both the separately compiled midpoint packet
and the independent source-geometry oracle in every RGBA pixel, with 11,259
midpoint pixels covered. Reusing the left endpoint's tile list gave 76 RGB
mismatches. Missing kicks, altered ALPHA and stale/wrong-submit ownership
are rejected; all six captured live bindings remain unchanged. ASan/UBSan
run with the raster suite: 17 passed on offscreen Vulkan/llvmpipe.

The two poses originate in captured game packets. Texture, palette,
background and other GS state are fixture inputs. The test does not justify
compositing over the existing rendered actor or sending a new live present.
Receipt: `logs/agent-runs/at1-kind0-mid-final-c6afdf33db634fa38249f3757104f81f/kept/out/pytest.log`.
