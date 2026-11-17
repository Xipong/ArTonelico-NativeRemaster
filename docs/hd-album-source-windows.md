# Use an HD album file without cutting or re-encoding it

The source-index authoring tool can emit a V2 manifest window with an explicit
physical PCM frame offset:

```sh
python tools/music_pack_source_index.py --disc disc.at1pak --hall-entry 1 --file "HD/album.flac" --source-begin 48000 > music-pack.txt
```

The Music Hall selector is the original catalog entry, not the visible unlocked
row. `--member` is also supported. Without `--source-begin`, the tool still emits
a V1 template. With it (including zero), it emits V2 and selects exactly the
original game's full declared frame count, including the original post-loop tail.
The end offset is computed with checked unsigned 64-bit bounds. The source file
must contain the entire window; the native pack checker rejects an oversized cut.

Offsets are PCM **frames**, not bytes or ADX blocks. At the admitted 48 kHz rate,
48000 frames is one second. This is an explicit trim location, not automatic music
alignment. Find the correct offset in your own HD recording; different edits,
arrangements or timing still require deliberate authoring. No resampling, padding,
time stretching, gain change or lossy conversion is performed by this tool.

Original loop begin/end remain relative to the selected window and are not shifted
by the physical album offset. Experimental game loops remain default off. The
native checker must still validate the actual WAV/FLAC (PCM16/24 stereo 48 kHz),
logical frame count and loop geometry; `--check-music-pack-deep` additionally
verifies decoding. Source metadata matching and decode verification do not prove
live game sync or seamless audible playback.

This uses the existing source-bound PCM replacement and original game transport.
It does not create a parallel player, register SIF or acquire ownership from a
StartAfs flag. The authoring tool reads only metadata from the private disc and
never copies original music into the pack. It does not open or change the HD file.
