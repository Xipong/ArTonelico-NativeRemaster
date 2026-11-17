# Lossless pack admission module

`native_lossless_manifest.inc` groups the existing bounded line/UTF-8 helpers
with `LosslessMusicCatalog::load_manifest`. The helper code and public method
bodies are unchanged. They remain private to the original single translation
unit; the helpers merely move next to their only production caller, after the
catalog implementation is defined. No public API or format is added.

The admission boundary still accepts the existing V1/V2 records, quoted relative
UTF-8 paths, source windows and loop metadata. Limits, path containment checks,
error messages, duplicate handling and unsigned parsing are preserved. It builds
a pending catalog and swaps it only after complete validation, incrementing the
same revision once. Failure retains the old catalog/readers. File identity,
decoding/cache state and runtime source leases remain with their existing owners.
There is no independent parser service, additional resource resolver or playback
clock, and no weakening of original fallback.

A strict test-side reconstruction restores both pre-split catalog versions and
checks their hashes. The previously published reader symbol/closure test now
expands both reviewed fragments rather than silently losing its baseline.
Standalone staging requires the manifest fragment; builder/package decoder
inventories include it. Existing Unicode/malformed-manifest and WAV/FLAC/source-
window tests exercise the same public admission method. No full game build,
media publication or live playback claim is involved.
