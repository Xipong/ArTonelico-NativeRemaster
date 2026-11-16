# Passive command / playback-pipe evidence

This is opt-in diagnostics, **not native playback**. The existing 24 ELF-bound
ADXT/game hooks still execute every original instruction. To capture locally
from a fresh build in PowerShell:

```powershell
$env:AT1_NATIVE_MUSIC_TRACE='1'
.\ArTonelico.exe
Remove-Item Env:AT1_NATIVE_MUSIC_TRACE
py tools/summarize_music_trace.py diagnostics/native-music-trace.json
```

The trace is written under the selected data directory's `diagnostics` directory
on normal/handled exit. An existing trace is refused, not overwritten: move it
before another capture. Start music, enter/leave a battle or other music-changing
scene, open/close the menu and quit normally. Only actual calls are evidence;
these actions do not promise that the driver invoked Pause or every API.
The summary explicitly lists missing hooks. No file is sent anywhere.

## New correlation, existing capture policy

Every retained event now carries EE scheduler ticks, video frame and an optional
SoundPipe snapshot: accepted input frames, dropped input frames, delivered game
frames, inserted silence, starvation events and nominal source-frame position.
The provider is installed only inside the existing `AT1_NATIVE_MUSIC_TRACE=1`
verified-ELF setup. Headless runs have EE timing but no pipe. Busy pipe snapshots
are invalid rather than blocking the audio callback. Snapshot work is skipped
for disabled, unknown, coalesced, sampled and capacity-rejected events.

`source_position_frames` is the floor of SoundPipe's existing nominal position.
It is **not** the hardware/DAC audible sample counter, not per-cue accounting,
and not proof that a particular cue owns the PCM. WSOLA and flush/load may jump
this position. EE time can rewind on load; cumulative host counters need not.
Pipe fields are a mutex-consistent device-stat snapshot with the current atomic
producer head, not an atomic causal observation of both threads. They narrow
the missing command/clock relation without claiming exact driver ownership.

Capture remains fixed at 2048 events, at most 512 polls, with control reservation
and explicit losses. Maximum fixture output including clock metadata is about
6.1 MB, below the existing 8.4 MB test bound. The local summary tool refuses input
above 9 MiB and emits no handle bytes, registers, PCM, names or paths. The raw
existing capture contains bounded game-memory snapshots; review it before sharing.
No new callback, counter or lock executes on the device thread. Disabled mode
only retains the observer's existing early return; no pipe query is made.

## Checks and limits

`python tests/test_native_music_clock.py` runs the existing nine capture modes
under normal and UBSan builds, CPU/full guest-RAM invariance, precise provider
call bounds, real SoundPipe render/flush/concurrent snapshots, the actual window
adapter, opt-in binding and source mirrors. No live game, Windows full build,
listening test or original driver command-completeness claim is implied.
