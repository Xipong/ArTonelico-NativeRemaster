# Presentation settings and measurement

`native/at1_player_settings.hpp` owns the suggested presentation limits:
30, 60, 90, 120, 144, 165, 200, 240, and 0 (uncapped). The Win32 launcher
and the existing debug quickmenu consume the same list. Custom nonnegative
integer limits remain supported. Settings still use the existing transactional
apply, confirmation, rollback, and persistent INI backend.

The cap belongs to `upstream/runtime/host/presentation.hpp`. It controls actual
host presentation opportunities; it does not change EE or SPU clocking. A
120/165/200/240 limit does not generate extra animation pictures from a 60 Hz
game producer. Independent high-frequency animation/interpolation and the retail
System-menu entry remain separate work. No new in-game menu is claimed here.

## Metrics

`[window-stats]` keeps lifetime EE/presentation/failure/cap/interval counters.
`median_ms`, `p95_ms`, `p99_ms`, and `max_ms` describe at most the last 240
successful presentation gaps; `recent_intervals` states the actual sample count.
Median averages the middle pair for even counts; percentiles use nearest rank.
The window title uses the same snapshot. These values are not GPU execution
times and are not whole-session tail statistics.

`tools/compare_frame_timing.py` compares captures with identical game frame IDs.
Without `--range`, it uses the complete capture rather than a fixed scene's frame
numbers. Its result includes median/p95/p99/max, sample count, process CPU totals,
and workload counters. Explicit ranges remain available for matched scenes.

## Validation

Portable production-class checks:

```sh
python -m pytest -q tests/test_host_presentation.py tests/test_compare_frame_timing.py
```

They cover every preset, live changes, persistence without changing the game
speed setting, independent simulation counters, small timing jitter, no catch-up
burst after a stall, bounded sample eviction, and concurrent snapshots. Test
timestamps are synthetic algorithm inputs, not game performance measurements.
The existing settings transaction fixture and telemetry parser also passed.

The Windows frontend and GPU runtime still require their documented toolchain.
This change has no completed real-game performance comparison or visual check.
