# Native presentation mode and queue configuration

The embedded player and in-game PC Settings share the same canonical settings.
Presentation mode and frame latency take effect during the in-game **Preview**
on the active swap chain. **Keep** persists the request; Cancel, focus loss or
timeout restores the previous configuration.

```ini
[launcher]
present_mode=fifo
frame_latency=2
```

```text
ArTonelico.exe --present-mode fifo --frame-latency 2
```

`present_mode` accepts `auto`, `fifo`, `mailbox`, `immediate`, or `relaxed`.
`frame_latency` accepts `0` (backend default) or `1`–`8` (requested maximum frame
queue latency). Defaults are `auto` and `0`. These settings do not change the
presentation FPS cap, EE/game speed, audio clock, or original animation rate.

Auto uses Mailbox when offered and otherwise uses synchronized FIFO. Immediate
and relaxed FIFO may tear and are only selected explicitly. The native backend checks the supported-mode
list and logs the actual mode if the requested one is unavailable. Queue latency
is a backend request, not a measurement of input latency.

WGPU is the sole renderer. No renderer selector or external GS restrictions
remain. The embedded startup clears inherited `PS2_*` overrides and installs the
validated environment in the current process. In-game video-setting saves
preserve the selected presentation values.

The focused tests exercise canonical settings validation, all valid mode/latency
combinations, narrow/wide environment assembly, persistence and the actual
embedded environment installer with synthetic OS access. They do not certify
physical VRR, end-to-end latency or live-game performance.
