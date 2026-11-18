# Bounded native-disc TIM2 import

`build_native_resources.py --native-disc disc.at1pak` is an alternative to
`--rpk RPK.BIN`, not a new runtime backend. It uses the existing AT1PAK reader
and the ISO root parser also used by the audio-module extractor. The embedded
boot must equal the externally verified ELF. ELF descriptors select an FP;
only its bounded bytes are read after directory/boot checks. Accessed blocks
are CRC checked. A header's source SHA is not authentication, and no full-disc
SHA verification is claimed. Source files are never rewritten.

`--root-name` and `--include` retain their existing selected-resource semantics.
Every decoded TIM2 still requires byte equality with an independently obtained
`--references` file. This is not a second decode using the same Python codec.
Original source coordinates, compressed hashes and selected resource IDs are
unchanged. The emitted receipt records bounded native-disc IO separately.
The existing explicit edit/rebind, generated-header rebuild and compiled runtime
admission remain mandatory. This is neither hot reload nor arbitrary format
support. All outputs must be fresh, as for the existing extracted-RPK producer.

The root parser was moved without changing its AST; it is deliberately the
existing narrow ISO root parser, not a general filesystem implementation.
Source/archive inventories bind both reader modules when the archived producer
uses them; old self-contained producer archives keep their old closure.

Tests distinguish synthetic reader/envelope parity, private original-AOT decoder
reference evidence, real CPU Session prepare/finish, and actual SOURCE/PLAYER
export validation. None of those constitutes a live scene/GPU visual result.
Private disc, ELF, decoded reference, generated retail AOT and outputs are not
repository content. Windows execution remains unverified.

## Private acceptance boundary

The non-font case selects `fpack/battle.fp`, root 2355, member 11,
`res/TIM/battle/AT_BATTLE.tm2.lzr`. Its 10,267 compressed bytes have SHA-256
`2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e`.
An independent private driver ran the original AOT integer decoder leaf
`0x1037bc` to `0x103a80` with a checked memory facade and two budgets. No native
or Python decoder was linked into this oracle. Both runs produced 33,856 bytes,
SHA-256 `26ad39b9aec4b37b82a0bcdc2634e6e3a7bc44e8105af8e689f7af94b135469a`.
It proves original leaf output bytes, not original allocator or gameplay.
The import test requires these independent bytes as its reference, changes an
image byte through the existing directory workflow and runs the generated
header against real CPU Session admission/prepare/finish. Old compiled binding
refuses the changed resource; original source bytes remain unchanged. This is
not a rendered battle or a GPU screenshot comparison.
