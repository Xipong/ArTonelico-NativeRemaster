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

Auto uses Mailbox when offered, otherwise FIFO; it does not select Immediate
or relaxed FIFO. Startup and Preview use the same capability policy. An
unavailable startup request falls back to Auto; a newly requested unsupported
Preview is refused before reconfiguration. The GPU log shows the selected mode.

`frame_latency` is a **swapchain hint**, independent of the runtime's hard limit
of two outstanding live GPU submissions (one while exact presentation capture
is armed). A submission is not a display frame. Try `1` for less swapchain
queueing and `0` for the backend default if pacing or throughput suffers. Neither
the hint nor native present-call intervals measure input-to-photon latency.

No mode name certifies VRR. For example, the pinned DX12 backend's supported
Immediate mode uses `DXGI_PRESENT_ALLOW_TEARING`, which can allow the driver/OS
to use VRR, but can also tear on a fixed-refresh path. To check a particular
Windows setup, enable adaptive sync on the monitor and in the OS/driver, use a
supported present path with a cap below the display maximum and within its VRR
range, and verify variable *displayed* cadence with an independent scanout
observer (monitor refresh counter or display timing trace). A reported desktop
refresh, the list of WGPU modes, or a successful `wgpuSurfacePresent` is not
that evidence.

WGPU is the sole renderer. No renderer selector or external GS restrictions
remain. The embedded startup clears inherited `PS2_*` overrides and installs the
validated environment in the current process. In-game video-setting saves
preserve the selected presentation values.

The focused tests exercise canonical settings validation, all valid mode/latency
combinations, narrow/wide environment assembly, persistence and the actual
embedded environment installer with synthetic OS access. They do not certify
physical VRR, end-to-end latency or live-game performance.
