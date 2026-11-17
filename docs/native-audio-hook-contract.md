# Native audio replacement boundary

`native/at1_audio_contract.hpp` is the provider-facing contract. It depends only
on standard fixed-width integers, spans, string views, and a forward declaration
of `ps2::Cpu`. The catalog/file decoder includes it without importing the CPU
layout, passive trace records, loop diagnostics, or ADX accelerator API.

`at1_native_music.hpp` remains the compatible adapter header: it includes the
contract and retains the existing namespace, function signatures, field order,
enum values, retail digest, and default arguments. Existing generated hooks and
consumers need no call-site changes. The runtime include mirrors are identical.
No runtime algorithm, admission condition, loop opt-in, queue, or clock changes.

## Ownership and fallback

- The game adapter owns guest source identity, lifecycle validation, and commit.
- The catalog provider validates source metadata and fills borrowed staged PCM
  synchronously on the existing EE owner. It cannot retain spans, reenter the
  adapter, start another player, or take ownership of the game's SIF queues.
- Header acceptance is not a license for a different length, loop, or source.
- A rejected request preserves original decoded PCM for that request. A later
  rejection is not a guarantee of an inaudible transition from earlier HD audio.
- Configuration and binding invalidation require stopped EE. Reset/load and
  timeline discontinuity still invalidate the same bindings as before.

The native-format pack remains independently editable; original private media
is the reference, not a required public source asset. This refactor adds no
conversion, resampling, playback capability, or new pack format.

## Source and packaging integrity

The standalone contract is staged by the source builder, included in portable
source packages, required by source-stage validation, and hashed in both the
instrumentation receipt and its build/package validators. Old receipts lacking
the newly required dependency must be regenerated; they are not silently trusted.
No game build is run by this checkpoint.

`test_audio_contract_boundary.py` compiles the contract and actual catalog
provider with a deliberately poisoned `ps2/cpu.hpp`, checks legacy declarations
and mirrors, and checks staging/receipt dependencies. The existing replacement
regression exercises transactional PCM/fallback, invalidation, metadata admission,
and the manifest-to-provider path under UBSan. These are bounded tests, not live
playback qualification.
