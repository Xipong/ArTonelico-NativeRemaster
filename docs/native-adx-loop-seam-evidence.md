# One real ADX track and an offline loop seam

`test_native_adx_real_loop.py` is optional, using the same private input variables
as `test_native_adx_real_disc.py`. No music, header bytes or original AOT is stored
in the repository. A reference WAV exists only in a temporary directory and is
removed when the test completes; never distribute that file.

The bounded selection is member 85 of the verified disc's stream archive:
2,425,504 frames, 75,797 stereo blocks, with declared frame loop
[114,848, 2,418,848). The test checks both compressed byte offsets against those
frame boundaries, executes the original coefficient builder, and compares the
entire track's native block CPU state and full final guest RAM against the pinned
original block decoder. This includes PCM and prediction histories.

At the boundary it explicitly supplies prediction history captured at loop start,
then compares two replayed blocks against the original decoder and the linear
reference. A zero-history control must change PCM. A temporary PCM16 reference
registered with the production catalog is read across the seam over three wraps;
left and right channels must match the same original samples exactly.

This is an offline decoder/catalog test, NOT evidence that the actual game's
loop controller captures/restores this history correctly, nor live replacement,
listening, click-free artistic looping or hardware qualification. Supplying the
saved history is a test assumption, not an observed live game transition.
Experimental game loop replacement therefore remains opt-in and default off.
The existing source24-to-mixer16 limitation is unchanged.
