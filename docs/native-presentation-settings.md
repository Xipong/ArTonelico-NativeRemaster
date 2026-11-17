# Native presentation mode and queue configuration

The launcher settings window now exposes **Подача кадров · native GPU** and
**Очередь кадров**. Save applies them on the next game launch, not to a running
swap chain. The scrollable settings page includes these controls at all supported
window heights. The same configuration is available in the canonical INI/CLI:

```ini
[launcher]
present_mode=fifo
frame_latency=2
```

```text
ArTonelicoLauncher.exe --present-mode fifo --frame-latency 2
```

`present_mode` accepts `auto`, `fifo`, `mailbox`, `immediate`, or `relaxed`.
`frame_latency` accepts `0` (backend default) or `1`–`8` (requested maximum frame
queue latency). Defaults are `auto` and `0`, so existing backend behavior remains
unchanged. These do not change the presentation FPS cap, EE/game speed, audio
clock, or original animation rate.

FIFO requests synchronized presentation. Immediate may tear. Mailbox and relaxed
FIFO depend on surface support. The existing backend checks the supported-mode
list; an unavailable request keeps its fallback mode and writes the actual mode
to the runtime log. Queue latency is a backend request, not measured input latency.
No VRR, latency reduction, or new animation-frame guarantee is implied.

Non-default mode/queue settings require `renderer=native`; the launcher rejects
those overrides for the PCSX2 backend rather than pretending they took effect.
The launcher sanitizes inherited `PS2_*` variables, so selecting Auto does not
accidentally retain a stale shell override. In-game video-setting saves preserve
these advanced keys but do not change them or apply them live.

Tests execute the canonical configuration helper, the real child-environment
assembly with synthetic OS environment access, both narrow/wide character paths,
45 valid combinations, invalid values, persistence preservation, and GUI wiring.
Win32 controls have not been visually accepted on a live Windows desktop in this
checkpoint; no new game build or gameplay acceptance is claimed.
