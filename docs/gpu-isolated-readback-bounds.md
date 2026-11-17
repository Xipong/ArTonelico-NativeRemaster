# Isolated compute replay: bounded binding readback

Real B01 source-state replay exposed a verifier failure: at scale 1 its scratch binding is 8 MiB, while the ordinary download staging buffer is 4 MiB. The verifier attempted an 8 MiB copy into that 4 MiB destination, which triggered a wgpu validation error before comparing replay results.

The fix changes only the three verifier binding reads. `read_replay_buffer` validates source/staging handles and uses `bounded_readback::copy` to divide the requested range into staging-sized, four-byte-aligned chunks. It rejects null/zero/unaligned requests, insufficient source range, tiny staging capacity and host pointer-size overflow before dispatching a copy. A failed read stops the loop; output may contain a prefix and is never consumed after false. The ordinary `read_back` function, live download buffer, buffer sizing, scheduling, source timing and presentation behavior remain unchanged.

The synthetic ASan/UBSan regression covers a range larger than three staging buffers, exact capacity, a final short aligned chunk, invalid ranges/alignment, failure in the second chunk, and output sentinels. It also verifies that all three production verifier reads use the bounded path.

## Actual isolated GPU acceptance

`tests/test_hse_isolated_replay.py` builds the unchanged production compute pipeline with the existing optional test-only OpenGL adapter seam. Its test translation unit exposes only start/finish calls for the existing isolated verifier. `PS2_GPU_REPLAY_VERIFY=2` provisions the production copy-source resource usages before capture. Original B01 source packets for cel 0 and rotated cel 8 pass through the production GIF/GS path; the verifier copies initial resources into separate owned buffers and reruns the captured fixed commands there.

Acceptance requires `MATCH`, zero mismatch binding bits, zero mutated-live binding bits, and exact CPU/GPU RGBA equality for both cels. The verifier compares all retained bindings, not just the final displayed image. No shaders, source commands, test images or game data are embedded in the repository. The observed adapter is OpenGL llvmpipe software; no physical performance claim.

This proves that the existing fixed-command isolated GPU context executes these actual source captures without mutating live GPU bindings. It is **not animation interpolation**, an owned scene/background, a live actor/camera lifetime proof or a presentation ACK integration. The production verifier remains opt-in, and normal presentation/download behavior is unchanged.
