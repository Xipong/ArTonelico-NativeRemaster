# Author an HD music pack against your actual game source

The standard-library-only `tools/music_pack_source_index.py` reads your private
`disc.at1pak` without extracting audio or changing the game. It verifies the
embedded boot executable against the supported profile, archive bounds, ADX
metadata and CRCs of accessed blocks. It does not recompute the complete image
hash or certify live playback. Outputs contain metadata only.

## List exact source requirements

```sh
python tools/music_pack_source_index.py --disc disc.at1pak > source-index.json
```

The current supported disc contains 121 members: 17 finite and 104 looped.
Only 32 looped members satisfy current experimental geometry requirements:
positive, 32-frame-aligned loop endpoints and matching compressed byte offsets.
The exact full source length may include a partial-block post-loop tail; do not
round or discard that tail.
This is not an invitation to enable loops: they remain opt-in and default off.
Unsupported/mismatched tracks retain original playback.

## Create a one-track manifest without guessing loop points

```sh
python tools/music_pack_source_index.py --disc disc.at1pak --member 120 --file "HD/track.wav" > manifest.txt
```

The template gives exact frame count, stereo/48 kHz requirements and source loop
points. Paths must be relative, stay inside the pack and name WAV/FLAC. Unicode,
spaces and quotes are escaped for the native parser. The command does not create
or resample your audio file. Use lossless material you are authorized to use.
PCM24 files convert explicitly to the current PCM16 mixer; this is not 24-bit
end-to-end playback. For a looped track, keep the source's post-loop tail when
present: loop end is not necessarily file end. Unaligned unsupported loops are
refused rather than generating an unusable manifest.

The manifest has one header. When combining templates, keep one header and merge
only the track rows/comments, never duplicate identities. For album windows,
use the existing V2 manifest support; the report compares its logical window
length and relative loop points, not the entire album duration.

## Validate the actual pack, then compare source metadata

```sh
ArTonelico.exe --check-music-pack-deep manifest.txt > pack-check.json
python tools/music_pack_source_index.py --disc disc.at1pak --check pack-check.json
```

A native checker exit code 3 can mean a valid pack has no ordinary finite-track
candidates (for example, only experimental loops). Its JSON must still say
`valid: true` before source comparison accepts it. Source comparison returns 0
for matching metadata, 3 for track mismatches and 2 for invalid input. It reports
wrong identity, duration, sample rate, channels, loop points or unsupported source
geometry separately. The native report must be regenerated after changing files.

`reported_pcm_fully_verified` repeats the supplied native checker's result; the
Python tool does not decode your replacement audio. A matching metadata result
is not game binding, waveform/phase alignment, live scheduling or listening
qualification. An HD recording can have identical duration and still be the
wrong edit or phase. It needs its own alignment/listening work; these checks
never enable experimental playback or alter pack/game settings.
