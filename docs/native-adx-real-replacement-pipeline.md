# Real source PCM through the original loop-controller fixture

The optional `test_native_music_real_loop_pipeline.py` uses private disc, ELF and
original generated-code inputs. It first executes the existing full-track native
versus original decoder comparison for member 85 (75,797 blocks). Its temporary
WAV contains only PCM decoded by that verified original path; neither it nor the
private original header is committed or retained after the test.

The production replacement provider then receives exact archive/member identity
0:85, the real 1,868-byte header, its parsed loop fields and full source frame count.
The source's post-loop tail is retained, rather than pretending the loop endpoint
is the end of the file. PCM is supplied to decoded-job contracts at the same
frames as the original reference. The original extracted completion, ring
publication, intro/repeat callbacks and complete history capture/restore helper
chain run unchanged. The queue contracts remain controlled fixture inputs.

One intro and four loop bodies pass through the real production replacement
provider. The test compares every admitted PCM sample against the original
reference and requires full final CPU and guest RAM equality against replacement
disabled, including the PCM rings. Prediction history at callback boundaries is
supplied from original decoded samples; actual original helpers capture/restore
it and the test checks all four restored predictors.

Negative cases cover default-disabled loop replacement, mismatched raw/parsed
header loop fields, wrong archive-member identity, wrong pack loop points, and
compressed source cursor drift before and during the intro. On rejection the
original reference PCM remains unchanged, with identical original CPU/RAM and
source accounting. A valid prefix before mid-intro drift is not retroactively
replaced or padded.

This establishes no *additional PCM difference* across these offline seams; it
is not a guarantee of perceptual clicklessness, live game scheduling, device
buffer behavior, or proper authoring of an unrelated HD album. This fixture does
not execute the live filesystem/queue/decoder scheduling loop. Replacement loops
remain opt-in and default off until those live conditions are qualified. Source
24-bit packs still convert explicitly into the existing 16-bit mixer.
