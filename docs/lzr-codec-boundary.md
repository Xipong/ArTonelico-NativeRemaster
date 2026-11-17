# Byte-only LZR codec boundary

`at1_lzr.decompress_lzr` contains the published decoder body, without file access,
asset identity, caching, guest allocation, or renderer/stream ownership. The
`artonelico_resources.decompress_lzr(data, maximum_size)` entry point retains its
signature and supplies the existing `FormatError` type. An exact adjacent-file
loader preserves explicit `spec_from_file_location` imports without changing
`sys.path` or registering/overwriting an `at1_lzr` module in `sys.modules`. A
same-named module already loaded elsewhere cannot redirect the codec. Header/token validation,
error messages and ordering, overlapping back-reference behavior, output limit
and returned bytes remain unchanged. The standalone codec defaults to ValueError;
its optional exception constructor is an adapter boundary, not an admission rule.
Evd/TextRecord classes and their defining module are untouched.

This is not a new codec, gameplay backend or streaming implementation. It does not
make a compressed asset valid for the game, authenticate source bytes, alter an
archive or change malformed-input policy. The default 128 MiB decoder limit and
smaller caller-specific limits are preserved, not increased. Original resources
are not included in source delivery.

## Dependency closure

Current resource build inputs bind the sibling `tools/at1_lzr.py`. Slice source
provenance includes it only when the archived/current resource module loads that exact sibling;
legacy standalone source closures stay valid. Historical PLAYER receipts without
the sibling remain readable because no Python runs in those bundles. SOURCE
verification recomputes the closure from the actual archived resource module.

The same dependency is bound by the texture-label source producer and checked by
its SOURCE/PLAYER validator. Missing or drifted sibling bindings are rejected for
new dependent sources; old standalone resource modules preserve their inventory.
General SOURCE validation requires the codec when a dependent resource module is
archived, including name-text tooling outside a resource-slice build. SOURCE
packaging already copies and hashes tool files; no binary asset or player runtime
dependency is added.

Tests pin the decoder's original AST with only the explicit exception-parameter
substitution normalized. Synthetic coverage includes all token modes, overlapping
copies, malformed/truncated inputs, maximum-size/error-order parity and 2000
reproducible token streams. Executed producer/ZIP-validator tests cover legacy and
current source/player inventories, missing helpers and altered bindings. Existing
resource/choice-padding tests remain regression coverage; no full game build or
Windows runtime validation is claimed.
