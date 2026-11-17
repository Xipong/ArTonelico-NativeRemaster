# ADX adapter module and differential mutation targets

`at1_audio_adx.inc` contains the existing guarded sample-pair and block adapters,
including their unchanged source guards, arithmetic, history/register updates,
preemption gates and cycle accounting. The single compiled `at1_native_music.cpp`
now composes the checked read, passive trace, replacement, ADX and loop modules.
No second decoder, player, owner, or queue has been introduced.

The extraction is byte-preserving and the full original implementation is still
reconstructed by the migration test. Public API symbols are compared between the
staged translation unit and its expanded source. Canonical/runtime mirrors and
source-package/receipt dependencies include the new private fragment.

The five original differential tests previously mutated strings in the cpp. They
now use the test-only `audio_adapter_source.py` expander, which accepts exactly
the reviewed ordered fragment list and rejects missing, duplicate or nested
fragments. Each cycle mutation must change exactly one target. The decode-job
history mutation retains its exact target-count assertion. These negative runs
must still fail against the original source implementation; relocating code must
never turn them into successful no-op edits.

The separate RED controls are unchanged in meaning: mono-pair cycles, stereo-pair
cycles, mono-block cycles, stereo-block cycles, and stereo seed/history handoff.
Real leaf/job harnesses read private generated code and ELF inputs only during
testing; none of those bytes are added to the repository. The existing runtime
source-guard constants are merely moved, not expanded with new game data.

This is a behavior-preserving module split, not live playback qualification or
an expansion of native takeover. A rejected guard still executes the original
fallback. No full game build is required by these bounded checks.
