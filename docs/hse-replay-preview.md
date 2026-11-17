# Private offline HSE comparison

After the opt-in `tests/test_hse_state_replay.py` finishes, its pytest temporary directory contains the private 640x448 RGBA CPU/GPU readbacks. Run:

```
python tools/hse_replay_preview.py /private/readback-directory /private/hse-preview.html
```

Open the resulting HTML locally. It is self-contained: no network, external fonts, dependencies or uploads. Select original left/middle/right, owned midpoint, or the difference view; toggle original middle versus midpoint. Pixel differences and SHA-256 are calculated from raw four-channel readback. For visibility, images display RGB with opaque alpha; the difference heat map includes alpha-only discrepancies.

The tool requires all five exact-size readbacks and refuses to overwrite existing output. It does not run the game, access saves, claim animation cadence or authenticate arbitrary input files as original assets. Use output from the authenticated source fixture. A successful report is an inspection artifact, not live interpolation acceptance or a physical GPU benchmark.

**The generated HTML embeds game-derived images. Keep it private. Do not commit, upload or publish it.** Only the generator, synthetic tests and this document belong in source control. It is intentionally not a public website or release artifact.
