# Native caption fallback diagnostics

The actual scratch-DMA consumer now reports each refusal reason once per process:
`[at1-native-ui] scratch caption fallback reason=...; original packet retained`.
Previously its refusal was silent; only the separate standalone UI path logged
rejection, so a mixed original/native font could not be diagnosed from that log.

The line includes canvas dimensions/location and the relevant FRAME, TEST, ALPHA,
and ZBUF values. Reasons distinguish unavailable/disabled native pipelines,
non-primary or external rendering, active GS tracing, incomplete GIF state,
unsupported target format/write mask/pitch/wrap/origin, blend/depth state, bad
canvas opacity and allocation failure. Logs are bounded to fixed static reasons;
no game strings, packet contents or asset data are emitted.

This does not relax admission or force native output. Original packet playback,
GS state retirement and framebuffer ownership remain unchanged on refusal.
Producer-side omissions (no eligible caption was staged) are outside this log's
scope. Use the existing explicit native battle caption flags on a fresh boot.
