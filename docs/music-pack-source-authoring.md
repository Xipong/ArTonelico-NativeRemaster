# Author a WAV or FLAC music pack from the installed game

Run these commands from the source checkout with Python 3. Point
`--game-data` at the PLAYER's installed `game-data` directory. Older imports can
use `--disc /path/to/disc.at1pak` in its place.

## Find a cue and its original timing

```sh
python3 tools/music_pack_source_index.py --game-data "/path/to/PLAYER/game-data" > source-index.json
```

The report maps 121 original ADX filenames to the exact campaign stream member
IDs, rates and frame counts. It includes loop points for 104 cues and the
original 99-entry Music Hall mapping. It verifies the boot ELF and the original
stream table. It reads the ADX headers and, with `--disc`, checks the CRCs of
accessed AT1PAK blocks. It exports metadata only.

## Prepare your replacements

Export stereo 48 kHz WAV or FLAC with 16-bit or packed 24-bit integer samples.
Use the reported full frame count, including any post-loop tail. The mixer
converts 24-bit sources to PCM16. Put the pack in a separate directory from the
game's user data.

To replace several cues, give each file the same basename as its original ADX
cue. For example, use `wm_orika02.flac` for `wm_orika02.adx`. The command below
matches the filenames in the top level of the pack, copies the exact source
loop points into the current V3 manifest. Source-bound loops use the same
validated provider as finite cues.
Unmatched WAV/FLAC files and multiple files for the same cue are reported as
errors. Cues left out of the pack use their original audio.

```sh
python3 tools/music_pack_source_index.py --game-data "/path/to/PLAYER/game-data" \
  --pack-dir ./music-pack > ./music-pack/manifest.txt
```

For a single cue, name the replacement file explicitly. Save the manifest in
the folder containing the replacement file. `--member` and `--hall-entry` are
also available. Use `--source-begin` for an exact-length window into a larger album
file. Every generated pack uses V3 with explicit source-window columns.

```sh
python3 tools/music_pack_source_index.py --game-data "/path/to/PLAYER/game-data" \
  --cue wm_orika02 --file "My Orica recording.flac" > ./music-pack/manifest.txt
```

## Check the pack

Run the game's native checker against the pack, then compare its result with
the installed source metadata. This PowerShell command saves the check as UTF-8.

```powershell
& .\ArTonelico.exe --check-music-pack-deep "music-pack\manifest.txt" | Out-File -Encoding utf8 pack-check.json
```

```sh
python3 tools/music_pack_source_index.py --game-data "/path/to/PLAYER/game-data" --check pack-check.json
```

The native checker verifies WAV/FLAC metadata and decodes the selected PCM
windows. The source comparison checks identities, rate, channels, full length
and loop points. Check musical alignment and loop seams by listening through
cue transitions and repeats. The
game admits each replacement against the actual cue start, ADX header and
queue state. It falls back to the original cue if the binding fails. See
[the playback contract](native-lossless-game.md) for details.

## Select the installed pack in game

Copy the complete `music-pack/` folder beside `ArTonelico.exe` with its manifest
at `music-pack/manifest.txt`. Launch the game and open **Options → PC Settings**
from the title screen or **System → PC Settings** while playing. In **Audio
settings**, a compatible pack adds the **Soundtrack** row. Change **Original**
to **Installed**, choose **Save for restart**, and reopen the game. Use
**Original** and the same save and restart steps to restore the original music.

## Start a test with an explicit manifest

This command selects a manifest for one run. Relative paths start from the
folder containing `ArTonelico.exe`.

```powershell
.\ArTonelico.exe --music-pack "music-pack\manifest.txt"
```

## Existing manifests

The player accepts only `AT1_LOSSLESS_MUSIC_V3`. Regenerate V1/V2 manifests
with the commands above. Each V3 row has seven fields: archive, member,
quoted relative path, loop begin/end and physical source begin/end. Use `- -`
for either an absent loop or a whole-file source window. No loop-enable switch
or process override is needed; actual cue identity, header, frame count, loop
geometry and publication order still have to match before PCM is replaced.
