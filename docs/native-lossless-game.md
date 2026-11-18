# Opt-in lossless source at the real game PCM consumer

This adapter is independent of the experimental native CRI transport. It replaces
only validated decoded PCM before the existing game queue publishes it; it does
not start a second player or replace SIF/audio-device ownership. Original ADX
predictor history, scheduling, gain, pause, stop and transport continue running.

## Enable

Generate a manifest from the original cue names in your installed game using
[the music pack authoring tool](music-pack-source-authoring.md). The format
also supports explicit archive/member IDs and optional windows into album
files. WAV and FLAC sources use PCM16/24 stereo at 48000 Hz. Keep the pack in
its own folder, separate from user-data.

Open the native Windows launcher's optional settings window explicitly:

```powershell
.\ArTonelicoLauncher.exe --frontend
```

Then open **Настройки → Звук и музыка**. The ordinary no-argument launcher
continues directly into the game; these controls are not in the original System menu. Use
**Обзор…** to select the pack manifest (not a WAV/FLAC file), then **Сохранить**.
Unicode filenames and spaces are passed as wide paths. **Оригинальная музыка**
stages an explicit disabled pack; Save commits it. Canceling either the file picker
or the settings window does not clear your current pack. Saving unrelated settings
with an untouched empty field preserves an inherited environment pack.

The same section selects **Adaptive** (default) or **Direct** host output policy.
Both selections persist in `player-settings.ini` and survive in-game video-settings
saves. They apply on the next game launch, not by replacing a running music stream.
Path validation is shared with the actual launcher; source format/header admission
still happens in the game. A chosen manifest is not proof of qualified playback.
Choosing a V3 manifest enables guarded source-bound loop replacement for that pack.

Alternatively launch from PowerShell without setting an environment variable:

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
An explicit CLI value overrides INI. The native launcher GUI also saves this setting. It is not a live in-game
PC-menu toggle.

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

- Verified retail boot digest and v8 source-bound instrumentation (37 labels).
- Archive 0, `sound/stream/stream.afs`, explicit matching member ID.
- Actual successful StartAfs, one-shot transport reset, first positive ADX header
  parse, unique H→T→D→J ownership, and default native callbacks.
- ADX encoding 3, 4-bit, 18-byte blocks, stereo48k, finite or strictly source-bound looping v3/v4 header.
- Replacement is PCM16 stereo48k, **exactly the original frame count**, no
  implicit replacement loop. Explicit loops require a V3 manifest or the legacy override below. Decode jobs contain whole 32-frame ADX blocks; a final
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
Live-game loop qualification, arbitrary album timing, midtrack state restoration
and full native transport takeover remain separate work. The narrow source-bound
loop path below is separately opt-in; it does not replace the transport.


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
points. `source_bound_loops_enabled` is true for V3 packs. `candidate` means the
source fits the format constraints under the manifest's policy. The game must
still observe a matching fresh cue, header and frame count before replacing
PCM. Looped V1/V2 entries report `loop_requires_explicit_opt_in`. Sources
outside the loop geometry, permitted archives or frame limits carry the
corresponding reason.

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
test or an album-track mapping. The separate loop contract is described below.

## Source-bound loop packs

The V3 header opts the selected pack in to guarded loop replacement. Its track
rows use V2 fields, with `- -` in the last two columns for a whole file.
Generate one with `music_pack_source_index.py --enable-loops` and select it
through the normal `--music-pack` option. Playback starts through the
original campaign cue. To test loops on an older V1 or V2 manifest, use the
legacy process override:

```powershell
$env:AT1_LOSSLESS_GAME_LOOPS = '1'
.\ArTonelicoLauncher.exe --music-pack "music-pack\manifest.txt"
```

Remove the override to return to the manifest's policy. V1 and V2 default to
finite-only admission. V3 opts in without an environment variable. Pinned
controller fixtures cover repeat scheduling. Device output and seam listening
remain separate checks.
A loop row's frame count, begin and end must exactly match the observed original
ADX header and parsed fields, including the original compressed byte offsets.
Archive/member identity comes from the successful fresh StartAfs witness. Album
window offsets are physical-file coordinates; loop points remain relative to the
window. No points are inferred from file duration, filenames or musical content.

Only positive starts aligned to 32 frames are admitted. The end is an exact
visible-frame boundary; its compressed byte offset includes the final complete
ADX block. A partial final job is accepted only when original completion would
publish exactly the visible remainder, while padded PCM/history remain intact.
The exact full source length is never rounded or substituted for the loop end.
See `native-adx-partial-loop-end.md` for source-bound evidence and live limits.
The mapper requires every decode completion/publication pair, intro callback,
repeat transition and predictor-history restoration in order. Publication counters,
owner chain, source offsets, callback identity and loop counts must agree before
another PCM block can be substituted. Modes 1/2/3 follow their original callback;
a stopped/disabled loop, changed identity, missing/duplicate publication, changed
geometry, failed source read, reset/load or counter overflow drops the binding.
Original ADX continues. Fallback is not an invented seek or a new player.

`test_native_music_game_loop_aot.py` combines pinned original decoder completion,
ring accounting, queue-publication bookkeeping, job release and original
intro/repeat callbacks. The fixture supplies the external queue/history getter
contracts and begins publication after both channels have accepted the block.
It verifies 36 synthetic WAV/FLAC configurations (two ADX header versions, three
loop geometries, three control modes), four repeats, nonzero physical source
windows, exact PCM and full CPU/non-PCM RAM equivalence against original execution.
Negative cases cover changed header/geometry/cursor, mismatched album loop,
stop/reset, default-off admission and a deliberately mutated original callback.
This evidence does not establish actual device playback, gapless listening,
retail track mapping, Dolby processing or arbitrary loop support.

### Native WAV streaming

Sequential PCM requests now retain the native file stream's read-ahead buffer.
A seek is issued only on the initial read, a source-window/loop jump, reopening,
or recovery after a failed read. This avoids throwing away file buffering at each
small 32-frame decode callback. It does not add a second clock, audio thread or
PCM queue; partial reads still leave the original stereo fallback untouched.
Portable tests count actual stream-buffer seek calls and cover contiguous reads,
backward jumps, failed-read recovery and close/reopen invalidation. They do not
claim a measured live-game latency improvement.

### WAV editor export compatibility

The native source accepts both ordinary PCM WAV and the exact PCM16/24 stereo/48 kHz
subset of [WAVEFORMATEXTENSIBLE](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible).
Extensible sources must declare 16 valid bits in a 16-bit container or 24 valid
bits in a packed 24-bit container, the integer
PCM subtype GUID and explicit front-left/front-right mask `0x3`. Unknown channel
assignment, float data, padded precision, surround and other rates are rejected,
not converted. Valid extended headers do not require repacking the audio data.
PCM16 remains sample-exact. PCM24 uses deterministic nearest-even conversion to
the existing 16-bit mixer, not a 24-bit device path. Source windows and shared
stereo frame positions are unchanged; see [precision conversion](native-lossless-music-source.md#24-bit-pack-sources-existing-16-bit-mixer).

### Intro compressed-cursor guard

The original transport clears its compressed cursor at start. During the intro
it counts published ADX payload blocks from zero. At the intro-to-loop
transition it sets the cursor to the absolute ADX loop byte offset. The guarded
mapper checks the corresponding coordinate on each decode job. A cursor mismatch
revokes the binding before invoking the replacement provider; the
original PCM, decoder predictor history and publication state remain untouched.

Regression tests mutate the cursor before the first intro block and after one
valid block. The pinned original completion/publication/callback fixture then
continues through four repeats and compares full CPU/non-PCM RAM against the
same original execution. Already published replacement PCM is not rolled back:
a late rejection can have an audible seam, but subsequent jobs stay original.
This does not qualify live gapless playback or arbitrary seeking.

### Full pack PCM preflight (opt-in)

Before installing a pack, run:

```powershell
.\ArTonelico.exe --check-music-pack-deep "music-pack\manifest.txt"
```

Unlike the fast metadata/first-frame check, this decodes **every frame of each
selected source window once**, using the same native WAV/FLAC reader as playback.
It does not follow loops forever or skip source data after a loop's end. Memory is
bounded to decoder state plus fixed 8192-frame chunks; time and disk reads scale
with the pack. No disc, game startup, device or provider reconfiguration is needed.
The ordinary `--check-music-pack` remains fast and unchanged by default.

JSON `valid` still means manifest/probe validity. `deep_pcm_requested` identifies
the mode; `pcm_fully_verified` is true only if all selected source frames decode.
Each track reports `pcm_verified` and `verified_prefix_frames`, a successfully
read prefix rounded down to the last complete check chunk, not an exact corrupt
sample offset. Exit 4 means a PCM read/decode failed; 2 means invalid manifest;
0 means valid with ordinary candidate tracks; 3 means no ordinary candidates.
A loop-only V1/V2 pack can report verified PCM and exit 3. A loop-only V3
pack can exit 0 if its loop geometry is eligible.

This catches late FLAC truncation/CRC failures before gameplay, but is not a
content checksum, a permanent guarantee against later file changes, an audible
quality assessment, or proof of correct album alignment. `game_binding_verified`
and `playback_qualified` remain false. Existing exact header binding, original
fallback and the default-off experimental loop switch are unchanged. Only the
selected V2 window is scanned; unused material outside it is not qualified.

### Retail finite ADX header admission

Read-only inspection of the authenticated disc's `sound/stream/stream.afs`
found 121 stereo/48 kHz ADX v4 members: 104 with loop extensions and 17 finite
members with 40-byte headers. At byte34 of a finite header the six-byte CRI marker
starts; that location must not be read as a loop flag. The former hook incorrectly
rejected these finite sources despite synthetic completion tests passing.

The hook now mirrors the pinned original loop parser's extension threshold:
48 bytes for v3, 60 bytes for v4. Below that threshold the source is non-looping;
original parsed descriptor state must independently agree. Full extensions still
require valid loop flags and unchanged source-bound checks. Contradictory parsed
state or malformed complete extensions retain original PCM untouched.

Pinned original loop-parser extraction agrees on 260 boundary/availability cases,
including all 121 actual private headers with both exact and larger available
buffers. The committed test contains only synthetic fixtures and source hashes;
actual header input is an optional local-only file.

A minimal synthetic 40-byte header reproduces the old rejection (RED), then passes
the original AOT completion/ring/partial-tail comparison after the fix. No game
header bytes or music are distributed with this regression. Real disc geometry
and header-parser agreement are not live playback or listening qualification.
Source-bound loop replacement remains opt-in: 32 of the 104
looped members have aligned ends; the remaining 72 require the guarded partial-end
contract documented above. Metadata eligibility alone
is not sufficient qualification. This fix does not weaken those loop guards.
