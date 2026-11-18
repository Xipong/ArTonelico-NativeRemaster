# Adaptive audio resume: exclude released PCM

The in-game ADX adapter publishes decoded PCM to the original stream scheduler.
The SPU2 DMA/mixer emits 32-frame stereo batches at 48 kHz; the desktop
`queue_audio`/`audio_callback` pair connects those batches to
[`SoundPipe`](../upstream/runtime/host/stretch.cpp). In Adaptive mode, its WSOLA
stretcher may read behind its nominal position to align the next overlap. In
Direct mode it copies the incoming PCM instead. This fix is in the Adaptive
consumer, not in the ADX decoder, game loop scheduler, or SPU2 mixer.

After a flush, device reopen, or mode change, the producer may reuse the released
ring slots. The old search nevertheless reached as far back as frame zero (or
one seek window behind the current position), depending on stream position. It
could select discarded audio for a new overlap, even after the first callback
correctly flushed the queue. The same bug existed on entering stretch after
unity-tempo playback released frames. The search and the producer's retention
cursor now both respect the first frame of the current stretch run. Searches
within the run, the stereo offset, tempo controller and unity copy stay in place.

## Bounded sample comparison

The optional [retail witness](../tests/test_audio_cpu.py) opens the provided
`disc.at1pak` read-only, checks its recorded source identity and embedded boot
hash, and reads the predictor histories and first 356 stereo ADX blocks of
`STREAM.AFS` member 60. The in-game codec kernel decodes them with the known
500 Hz/48 kHz retail coefficients. The last 3,200 decoded frames (source frames
8,192–11,391) are the identical new input in both runs of each comparison.

The controlled difference is in the released queue: silence versus a copy of
512 frames of unchanged retail PCM positioned as a strong match for the old
search. At an imposed 150 ms producer gap, `SoundPipe` selected tempo 0.2 and
produced all 1,536 compared stereo frames with no drops or underruns. It was run
with separate 256- and 512-frame callback partitions. A separate `Stretcher`
case checks unity playback before entering stretch in the same stream.

| Compared PCM | Before (`a95afbe`, GCC) | After (GCC, GCC/UBSan, Windows clang) |
| --- | --- | --- |
| Flush, device reopen, Direct → Adaptive; each partition | 510/1536 stereo frames differed; peak channel delta 28868 PCM16 counts | 0/1536; peak delta 0 |
| Unity → stretch | 510/1536 differed; peak delta 28868 | 0/1536; peak delta 0 |

This establishes that old samples could affect the callback PCM, not that the
controlled transition is a known campaign event. The unchanged controls include
unity sample identity, pitch and anti-phase stereo, and production SDL dummy
callback/reopen coverage. No clip-rate, game-loop fidelity, physical-device,
or listening claim is made. The authored music/loop data, mixer gains, save
formats, and device settings were not changed.

From the repository root, with `AT1_DISC_PAK` set to the private matching pack:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-audio-resume -- \
  /home/xipong/agent-work-main/scripts/agent-python -m pytest -q -p no:cacheprovider \
  tests/test_audio_cpu.py -k stereo
```

Without the pack, only deterministic controls run. The Windows case also needs
`WINDOWS_CXX` and `WINDOWS_PYTHON` as described in
[portable validation](portable-validation.md#audio-and-state-compatibility-checks).
The wrapper discards the private prefix with the test object directory; its
optional JSON receipt records source hashes and aggregate comparison results,
not media or PCM.
