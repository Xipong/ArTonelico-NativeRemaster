# Exact visible loop ends, whole compressed ADX blocks

All 104 looped members in the observed disc have block-aligned starts; 72 have
partial-block ends. Their header end-byte offsets point past the complete final
ADX block, not `floor(end / 32)`. No frame endpoint is rounded or inferred.

The real member-17 fixture first runs with replacement rejected and executes
original completion/publication and intro/repeat callbacks. Its end is 897,368:
the final job decodes 32 frames, original completion publishes only 24, and source
accounting advances 36 compressed bytes. The original history helpers restore
the saved loop-start predictors after the final job's padded decode history.

Production's experimental mapper now distinguishes decoded frames from visible
frames. Admission requires a positive aligned start, exact total/end metadata,
`header + ceil(end/32)*36` as compressed end, and an unchanged source sequence.
A partial job is accepted only when `min(decoded, original_remaining)` equals the
visible loop remainder, and decoded size cannot consume an extra compressed block beyond the final
padded block.
The existing full decoded-buffer capacity/overlap checks remain in force. Only
visible PCM is staged/replaced; padding and decoder history are untouched.
Publication must then confirm the exact visible-frame increment AND full
compressed-byte increment before repeat/restore can proceed.

`test_native_music_real_loop_end.py` uses the private actual header and original
PCM for member 17 (913,432 frames, 28,545 blocks). Full original/native decode
CPU/RAM parity precedes production replacement through the original callback
fixture, for modes 1/2/3. Every visible sample and immediate padding is compared,
plus full final CPU/RAM. Exact-total/identity/loop-point/cursor-drift rejection is
retained. Wrong original remaining count or a buffer that fits visible samples
but not padding must reject without any RAM/PCM write. Mapper tests additionally
reject a floor-rounded end-byte pointer and exercise one-frame visible tails.

The source-index tool reports all 104 as metadata-eligible, not live-qualified.
The fixture supplies decoded jobs and queue availability; callback histories are
fed from original decoded PCM before the original helpers capture/restore them.
This does not execute the real asynchronous scheduler or test an audio device.
Experimental loops remain opt-in/default off. An unrelated HD edit still needs
phase/listening work, and late fallback can be audible between different
recordings. No crossfade, timing adjustment, raw music, original headers or
original generated code is added to the repository.
