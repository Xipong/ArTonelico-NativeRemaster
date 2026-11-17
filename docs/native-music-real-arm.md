# Original game capacity callback and ADX job arming

This extends `native-music-real-completion.md`. It is a bounded private-disc integration test, not a live playback qualification or a production takeover.

The fixture no longer writes ADX job channel count, input/output pointers, block count or armed/completed states for its positive decode path. It supplies an idle job lease and decoder format/source context. The full original decoder service starts from state 1, invokes the original game callback `3A1728`, which acquires both PCM circular-queue write leases, derives their position/capacity and remaining source frames, and then runs the original `399230` bounded block calculation, stereo job setup `399180`/`3AC0A8`, job arm `3AC108`, decoder and completion notification. Original publication returns unused queue capacity after committing the decoded frames.

Eight successive real ADX jobs produce 2048 stereo frames. Real initial predictor history and the actual original coefficient builder are retained. The independent PCM oracle checks raw decoder samples and the full native mixer output, including quantized silence. A busy job must leave owner and job state unchanged; repeated completed-service polls must not notify twice. Four negative executions omit the service, publication, packet DMA, or real initial history.

The rest of the original publication, descriptor queue, deferred DMA, slot-zero bridge, stream control and actual IRX/mixer path is unchanged. No second player is created. This test does not measure audible onset or run a physical device.

## Remaining boundaries

The compressed-source queue lease, decoder/source format and owner association, startup RPCs, serialized lock/cache adapters, checked DMA copy/status and pump invocations remain supplied. The original AFS reader and whole game scheduling are not executed. The prefix is not a full-track or loop qualification. Production replacement flags and fallback are unchanged; loops remain opt-in.

Run `tests/test_music_real_arm.py` with `AT1_GENERATED`, `AT1_ELF`, `AT1_MODULES_FP` and `AT1_DISC_PAK`. Source slices and ELF profile are pinned; all original generated code, disc bytes, IRX and PCM remain private temporary inputs. The integration runner uses UBSan; the coefficient helper also uses ASan. No game build is involved.
