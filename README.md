# Viola source-to-display timing

The main comparison uses the installed Windows PLAYER from source revision `8b46941ff542e814f0d31d5ac2b54755bb56c2eb`, executable SHA-256 `5d374a476abc2f4b68d83ad46780d40effd164196cc8c62df222e16aaa7317ff`. The Japanese Viola replay advances 1,580 EE frames. The scored window is sources 1420–1533 and the precise join also uses source 1419 as predecessor.

## Files and reproduction

- `display/native-a`, `display/native-b` and `display/qhd-control` are the same-build visible Windows captures at 640×448, 640×448 and 2560×1440. Each directory contains the process-filtered PresentMon export (`display.csv`), ETW session loss samples (`etw-session.csv`), engine timestamps and selected run metadata (`game/public-probe.zip`), and the calculated per-frame chain (`exact-join.json`). Native timestamp lines and timing values are retained as captured. PresentMon exports retain timestamps and presentation fields for the measured process.
- `display/earlier-qhd-a` and `display/earlier-qhd-b` are earlier 2560×1440 controls on executable SHA-256 `f6c03e0ad8e41b3165e3ad0ec69910f42356fc8da86410e311d8118d170dca8a`. Use the same-build QHD control above for the primary comparison.
- `gpu/native-640`, `gpu/scale-75`, `gpu/scale-100` and `gpu/scale-125` contain the timestamp-query passes. The three scale runs use a 2560×1440 window and raster targets of 1920×1080, 2560×1440 and 3200×1800. These passes run on a private Windows desktop and measure original scene GPU submissions.
- `scaling/` contains the scaled-run per-frame aggregates and hardware counters from two RenderDoc replay frames at 75% and 125%. Their World draw batches both contain 1,435 draws and 6,072 vertex shader invocations.
- `artonelico-viola-display-timing.json` contains the aggregated results and per-frame joins. `SHA256SUMS` records the contents of the archive.

Run the join with Python from the extracted directory. Each of the five re-derived join objects was checked against its original capture analysis.

```sh
python tools/research-source-to-display.py display/native-a --output native-a-check.json
python tools/research-source-to-display.py display/native-b --output native-b-check.json
python tools/research-source-to-display.py display/qhd-control --output qhd-control-check.json
```

Recompute the original scene GPU submission distribution from the raw Vulkan query results.

```sh
python -c "from pathlib import Path; import runpy; t=runpy.run_path('tools/analyze_viola.py'); _,log=t['read_probe'](Path('gpu/native-640/public-probe.zip')); print(t['distribution']([r['gpu_scene_ms'] for r in t['gpu_frames'](log,{})]))"
```

Vulkan FIFO, desktop 240 Hz, app cap 60 FPS, interpolation disabled. Display is the Windows ETW/PresentMon event. The previous EE source edge is a tick-start proxy.

Published for [issue #234](https://github.com/Xipong/ArTonelico-NativeRemaster/issues/234).
