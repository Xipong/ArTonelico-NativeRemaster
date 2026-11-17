# Native ADX: private-disc differential evidence

The optional `test_native_adx_real_disc.py` reads the authenticated executable and
bounded portions of the owner's `disc.at1pak`; it commits/exports no compressed
music, PCM, original generated code, or header dump. The AT1PAK reader validates
metadata and accessed-block CRC, and the embedded disc boot must exactly match the
pinned ELF. This test does not recalculate the whole logical ISO hash.

For the observed disc, `sound/stream/stream.afs` contains 121 ADX v4 stereo/48 kHz
members with cutoff 500. Thirteen headers supply nonzero initial left/right ADPCM
history. The test seeds that history rather than assuming zero, then compares the
first 256 stereo blocks of every track (8192 frames, about 171 ms each):

- 30,976 native blocks match the extracted original AOT block's entire CPU state,
  including histories and cycle charges, after every block.
- Entire guest RAM, including both PCM channels, matches after all 121 chains.
- A zero-history negative control changes the first decoded block for all 13
  nonzero-history tracks. The initial history is therefore material, not trivia.

`test_adx_original_coefficients.py` executes the pinned original coefficient
builder, its actual common small-angle cosine path and polynomial helper, using
private ELF constants extracted temporarily. It uses the runtime's EE FPU
semantics, not host `cos()` or a generic ADX formula. For 500/48000 the result is
7400/-3342. The real-disc test calls that helper instead of assuming constants.
Branches outside this observed common path deliberately fail; this is not a
qualification of every possible sample rate/cutoff or the complete math library.

The production native decoder already receives coefficients and histories from
the original caller. No guessed 7334/-3667 pair was hardcoded in the enabled
runtime; those values occurred only as arbitrary stress-test inputs.

Run locally with `AT1_GENERATED`, `AT1_ELF` and `AT1_DISC_PAK` pointing to private
inputs, then `python -m unittest discover -s tests -p test_native_adx_real_disc.py`.
Use `ASAN_OPTIONS=detect_leaks=0` where the workspace cannot run LeakSanitizer.
Without private inputs these tests skip. Only aggregate counts leave the harness.

This bounded prefix comparison is not whole-track playback, loop-seam listening,
a real audio-device check, or qualification of experimental replacement loops.
Those loops remain default off. Source 24-bit files still convert explicitly into the
existing 16-bit game mixer; these ADX checks do not establish a 24-bit output path.
