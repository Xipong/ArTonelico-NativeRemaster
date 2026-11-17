# Simulation and high-refresh presentation are different clocks

The native SDL/WebGPU presenter already schedules independently of the EE
vblank. `host/window.cpp::service_sdl_presentation` and GPU `present_again`
reuse a retained immutable display picture. A 240 Hz present counter does **not**
mean 240 distinct character/camera poses. The current patch does not claim that.

## Actual pacing fix

Without an audio device, or while the device is stalled, the former fallback
used integer-millisecond `SDL_Delay`, then advanced `g_last` to the intended
future deadline even if sleep returned early. The next short game frame could
subtract this future unsigned timestamp from the current counter, underflow,
and reset pacing phase. Even without underflow, fractional milliseconds were
not waited out. This introduced avoidable jitter in the source animation.

Both clock-paced paths now use `host_simulation::Clock` and the existing precise
`wait_until` loop. The helper preserves phase for ordinary jitter, guards early
calls and overflow, resets after two missed source periods, and is reset on
menu resume. Source cadence remains 50/60 Hz. Existing audio steering, audio-only
pacing, audio starvation ceiling and PS2_NO_LIMIT remain unchanged. Presentation
FPS is not an input to this clock.

Tests execute the production arithmetic for early calls, pause, ordinary
oversleep, long stalls and overflow; 6000 source steps at each of the 50/60 Hz
and 60/120/165/200/240 Hz combinations produce identical simulation deadlines.
These deterministic tests are not a live gameplay or display smoothness test.

## Boundary for genuine interpolation

The retained GPU fields are already rasterized GS pictures, not scene transforms.
Blending those images would ghost text and sprites, not reconstruct animation.
The thirty-slot actor registry at `0xd11e20` owns object identity but is not a
complete rendered scene: registration/removal and dialogue anchors are proven;
pose/animation ownership and the camera-to-VU draw boundary are not yet bound.
Real interpolation needs two immutable render-only snapshots with matching
actor generations, pose/camera transforms, discontinuity handling, and a draw
consumer that never writes interpolated values back to guest simulation.
Until that boundary is proven, the original animation/render path is retained.
