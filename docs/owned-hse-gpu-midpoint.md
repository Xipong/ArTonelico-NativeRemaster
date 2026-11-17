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
