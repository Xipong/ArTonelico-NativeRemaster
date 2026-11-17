# Opt-in lossless source at the real game PCM consumer

This adapter is independent of the experimental native CRI transport. It replaces
only validated decoded PCM before the existing game queue publishes it; it does
not start a second player or replace SIF/audio-device ownership. Original ADX
predictor history, scheduling, gain, pause, stop and transport continue running.

## Enable

Create an `AT1_LOSSLESS_MUSIC_V1` manifest as described in
[native-lossless-music-source.md](native-lossless-music-source.md), with explicit
archive/member IDs and relative WAV or FLAC files (PCM16, stereo, 48000 Hz). Copy/edit
[the example](../config/music-pack.example.txt); its member ID and filename are
illustrative, not a verified game track mapping. Keep the pack in its own folder,
separate from user-data.

Launch from PowerShell without setting an environment variable:

```powershell
.\ArTonelicoLauncher.exe --music-pack "music-pack\manifest.txt"
```

Relative paths are resolved from the launcher EXE, not the shell's working
directory. Absolute paths and spaces are supported. Missing files, junctions and
a pack directory overlapping user-data are rejected before launching/writing.
The runtime remains responsible for validating the manifest and source contents.

Alternatively add this to the selected launcher INI:

```ini
[launcher]
music_pack=music-pack\manifest.txt
```

`music_pack=` explicitly disables an inherited pack for that configuration.
An explicit CLI value overrides INI. This is an advanced INI/CLI setting, not a
saved in-game PC-menu preference.

For direct runner use, the documented environment route remains available:

```powershell
$env:AT1_LOSSLESS_MUSIC = 'C:\MyMusicPack\manifest.txt'
# Launch the port from this same PowerShell process.
```

The launcher preserves this inherited variable when no `music_pack` setting is
specified. An explicit setting replaces it with the validated absolute path.

No music is bundled, downloaded or converted. The setup log distinguishes a
configured pack from admitted tracks. On exit the log reports accepted header,
block and frame counts; zero accepted frames means original fallback throughout.
Remove the CLI option/INI value and unset the environment variable to disable it;
or explicitly set `music_pack=` in the chosen INI.

## Deliberately narrow admission

- Verified retail boot digest and v6 source-bound instrumentation (31 hooks).
- Archive 0, `sound/stream/stream.afs`, explicit matching member ID.
- Actual successful StartAfs, one-shot transport reset, first positive ADX header
  parse, unique H→T→D→J ownership, and default native callbacks.
- ADX encoding 3, 4-bit, 18-byte blocks, stereo48k, nonloop v3/v4 header.
- Replacement is PCM16 stereo48k, **exactly the original frame count**, no
  replacement loop. Decode jobs contain whole 32-frame ADX blocks; a final
  partial block replaces only the valid source tail. Header and decoded fields
  must agree; the original completion still owns padding and publication.
- Baseline is captured at header acceptance, not guessed from first arbitrary
  PCM completion. D136 is not reset by StartAfs; position is D136 minus the
  witnessed baseline. Every subsequent frame/counter/ring span must agree.

Changed IDs, album edits of different length, unsupported rates/loops, partial
reads, missing files, callback/counter/ownership drift or invalid memory spans
leave the original PCM untouched. Provider output is staged before committing
both channels. No silent resampling, downmix, normalization or extra compression.

Reset and any attempted save-state load revoke bindings, even a failed load.
The loaded state's current track uses original PCM until a new witnessed start;
there is no invented replacement position or unsaved side clock. A compatible
pack entry does not prove an album edit is synchronized: align the source and
listen through transitions before relying on it.

## Evidence and limits

UBSan tests exercise fresh-start witnesses with a nonzero old decoder counter,
two sequential blocks, transactional false/exception fallback, alias rejection,
stop/reset invalidation and a real synthetic WAV/manifest provider. ELF and
AOT label hashes are pinned and the complete source transform is checked.
These are contract tests, **not a live retail gameplay/audio A/B capture**.

The original integer mixer/transport can still change samples. This is lossless
source decoding, not arbitrary24-bit/high-rate bit-perfect device output. Stereo
pairs are retained; Dolby Pro Logic II decoding/certification is not claimed.
Actual game loops, arbitrary album timing, midtrack state restoration and
full native transport takeover remain separate work. The native CRI whole-track
streamer already tests source loops independently, but that does not qualify
retail ADX loop mapping.


## Check a pack without starting the game

From the game folder in PowerShell:

```powershell
.\ArTonelico.exe --check-music-pack "music-pack\manifest.txt"
```

This standalone diagnostic does not need `disc.at1pak`, a loaded game, SDL or an
audio device. The path is relative to the current shell directory (unlike the
launcher's `--music-pack`, which resolves relative to the launcher EXE). It uses
the actual runtime catalog/parser, including UTF-8 filenames, rather than a
separate permissive validator. Invalid manifests report the failing line and a
reason. Validation never replaces the running game's configured catalog/provider.

The JSON lists archive/member IDs, frame count, rate/channels and optional loop
points. `candidate` means only that the source fits the current nonloop hook's
format constraints. The real game must still provide a matching fresh track
identity/header and exact duration before any PCM is replaced. Looped sources
report `loop_playback_not_qualified`; other archives and unsupported lengths are
also explicitly marked. Do not remove a track's real loop metadata just to hide
that warning.

Exit codes: `0` valid catalog with at least one candidate, `2` invalid catalog,
`3` valid catalog but no currently supported candidate. `game_binding_verified`,
`pcm_fully_verified` and `playback_qualified` remain false. This bounded check
probes the source; it does not decode every FLAC frame or prove audible playback.

For phase-sensitive comparisons, the launcher also offers
[`--audio-mode direct`](native-audio-output-policy.md). It disables host time
stretching/notification tones, not original game DSP. Adaptive remains the default;
both paths are currently PCM16 stereo/48 kHz, not a high-resolution device bypass.

## Original completion and partial tails

The source-bound replacement accepts finite WAV/FLAC frame counts that are not
multiples of 32. It proves the complete decoded buffer span, then stages only
`min(decodedFrames, remainingFrames)`. Bytes beyond the valid tail are untouched,
and a decode larger than the final padded block is refused. The original AOT
completion still owns ring wrapping, published frame count, ADX byte accounting,
job release, predictor history and control state. No extra player or clock is
introduced.

`test_native_music_game_aot.py` pins the retail ELF and four original AOT ranges.
It compares full CPU state and all non-PCM guest RAM against unmodified execution
for ten lengths (1..16385), both WAV and FLAC, multiple job sizes and ring wraps.
It checks unchanged padding, overlarge-job/buffer refusal and duplicate-tail
rejection. A deliberate accounting mutation must fail. The fixtures generate
synthetic audio and never publish the private ELF/generated instruction bodies.
This is evidence for the real completion consumer, not a live-game listening
test, an album-track mapping or qualification of looping game replacement.
