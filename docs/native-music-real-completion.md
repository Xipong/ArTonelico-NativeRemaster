# Real ADX owner completion through native output

This bounded integration fixture extends `native-music-real-output.md` without changing production audio or enabling loop replacement.

The original 16-slot ADX scheduler decodes eight jobs from a private real-disc stereo ADX prefix (2048 frames, including nonzero initial predictor history). Instead of authoring completed byte/frame counts, the fixture now executes the full original decoder service at `399580`, its accounting routine at `3993F8`, its job status/release operations, and its completion callback at `398558`. Accounting derives 288 compressed bytes and 256 visible frames from each actual completed job. The callback increments owner counters, and the service transitions the owner to completed state. A second service poll must not notify again.

The unchanged downstream path executes original publication and circular queues, original PCM producer and deferred DMA publication, local descriptor queues and slot-zero bridge, original stream controls, actual native IRX queue consumption and native mixer. An independent signed-floor PCM oracle includes quantized leading silence. This checks complete sample content/order, not independently measured onset latency.

Negative executions omit completion, omit publication, omit packet DMA, or zero the real initial predictor history. Each must fail its corresponding observable assertion. Original source slices and ELF profile are hash-pinned. Original disc, generated code, IRX and PCM are extracted only into private temporary test inputs; none are included in the repository.

## Remaining supplied boundaries

The fixture still supplies armed-owner geometry, source/job arrangement, initial queue and RPC setup, serialized locks, checked DMA copy/status adapters and pump invocations. It does not execute the full game producer/start/read chain, prove real-time scheduling or shared SIF ownership, test a physical audio device, or qualify a full track or loop. This is not a live HD music takeover and does not instantiate a second player. Loop replacement remains opt-in.

Run `tests/test_music_real_completion.py` with the same private input variables as `test_music_real_output.py`. The integration executable uses UBSan; the separately invoked original coefficient helper uses ASan/UBSan. No game build is required.
