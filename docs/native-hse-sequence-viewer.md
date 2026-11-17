# Private B01_01INI sequence viewer

The asset name is used deliberately: this is not an asserted idle-loop classification. The final pose raises the sword and the tested source mode clamps rather than loops.

This extends the isolated B01 source-state replay from one cel to all nine cels of `B01_01INI.hse`. Private input requirements are unchanged: pinned Japanese ELF, original generated AOT, authenticated disc archive, and explicit wgpu headers/library. No original bytes or extracted/generated source belong in Git.

`tests/test_native_hse_sequence.py` executes original initialization/binding, advances the original actor once per controlled source tick, and draws each new cel. Durations come from the authenticated HSE and are checked against the original actor index/timer on every tick: nine cels, 76 ticks, then a tested terminal clamp for another 32 ticks. Drawing must not change either value. Reservations and FRAME/TEXA/ALPHA setup remain the explicit isolated fixture inputs documented in `native-hse-state-replay.md`.

Later cels use rotated parts. The fixture therefore extracts digest-pinned original trig wrappers, range reduction and sine/cosine kernels with their original ELF constants, rather than replacing them with host `sin`/`cos`. Unsupported reduction paths still throw. This establishes the bounded sequence input only, not arbitrary angles or every animation. Rotation is **not** admitted into the rigid-translation midpoint helper.

`tests/test_hse_sequence_replay.py` compiles actual CPU GS and production compute GS, renders all nine complete streams in independent processes, and requires every RGBA byte to match CPU versus compute. Multiple distinct outputs are required. The observed OpenGL adapter is llvmpipe software; this is not a physical GPU speed claim. Source trig and actor execution use ASan/UBSan separately from the compute driver.

## Local playback

After the opt-in replay test, point this tool at its private readback directory containing `sequence.json` and `gpu-0.rgba` through `gpu-8.rgba`:

```
python tools/hse_sequence_viewer.py /private/readback-directory /private/sequence.html
```

The offline HTML embeds the nine images, plays their original duration ticks at the controlled fixture's 60 source ticks/s, and provides pause/restart/cel stepping. RAF presentation samples elapsed time instead of advancing the source on every display callback. Synthetic Node tests execute the same timeline function at 30/60/75/120/144/165/240 presentation rates. This is an elapsed-time viewer test, not measured game VBlank or browser frame-delivery acceptance.

Default playback stops on the final cel, matching the tested terminal clamp. Optional preview looping is explicitly a viewer-only restart, not a claim about original actor loop flags. Hidden tabs pause. Stale RAF chains are invalidated on pause/step/restart so repeated toggles cannot multiply playback callbacks. RGB is displayed opaque for visibility; the replay tests compare raw alpha as well.

The tool validates bounded metadata, exact nine frame sizes and refuses to overwrite existing files. Generated HTML contains game-derived images: **keep it private; never upload, publish or commit it**. Only authored tools/tests/documentation are published. No game process, live GS state, user save, simulation cadence or presentation ACK is modified. Live high-refresh still requires the independently owned render context and source/resource/camera lifetime proof documented in the preceding checkpoint.
