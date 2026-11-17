# Controlled HSE occlusion replay

This opt-in regression extends the owned GPU midpoint fixture with a controlled opaque background and foreground rectangle. The thirteen actor sprites still come from the pinned original HSE/ELF/TIM path. The rectangles are authored test geometry, not extracted battle scenery or proof of the game's scene ordering.

The background is rendered before the replay snapshot. Actor and foreground are captured as two ordered submissions. Only the actor submission is translated and rebinned with the existing native helper and production tile builder. The foreground submission is retained unchanged. Replaying starts from separately owned pre-actor resources, not the final framebuffer containing the old actor.

Acceptance requires exact CPU/GPU equality at all three source positions, an isolated midpoint equal to the independently drawn middle, a CPU/GPU-identical bounded pre-foreground readback proving real actor pixels lie inside the rectangle, all those foreground pixels subsequently covered, and at least one original actor pixel restored to background. Every live shader binding and the original endpoint framebuffer must remain unchanged. A final fixed-command reraster must still match.

This catches the two basic mistakes of overlay interpolation: leaving the original silhouette behind and drawing the new actor on top of a foreground occluder. It does not establish actor suppression or scene/camera/resource ownership in live gameplay. The background, draw order, resource lifetime and source endpoints remain controlled fixture inputs. No runtime switch, defaults, simulation cadence or saves are changed. The OpenGL test seam can run on llvmpipe; that is software execution through the production compute API, not physical GPU performance evidence.

Run `tests/test_hse_gpu_occlusion.py` with the same explicit private-input and wgpu environment as `test_hse_gpu_midpoint.py`. No private captures, game data or images belong in Git.
