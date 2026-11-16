# Guarded native battle captions (opt-in)

This slice replaces only fixed character-name and ring-command sprites through
existing kind-0 `118b58` native caption hooks. It does not replace battle logic,
health bars, digits, frame art, ring movement, saves, or input.

## Enable after a cold boot

Keep the existing `PS2_AT1_NATIVE_LABELS` path to the verified Rodin v2 catalog.
Set either or both flags to exactly `1`:

- `PS2_AT1_NATIVE_BATTLE_NAMES=1`: eight fixed names, original 64×18 slots.
- `PS2_AT1_NATIVE_BATTLE_COMMANDS=1`: ten commands, original 91×23 slots.

Absent flags retain the original sprites. Existing catalogs, binding profile
hashes, and menu-heading layouts remain compatible. No new font download or
lookalike is used. Missing em24 Rodin faces or any preparation failure retain
original sprites for the entire affected group, not a mixed-font partial set.

Names use the separate straight, compact grayscale style with dark outline at
uniform 13/24 scaling of the embedded em24 contour. This is an artistic proposal
for better coexistence with the HP artwork, **not** a claim of identical outlines
to the original HP atlas. Commands reduce the accepted outline-A style uniformly
to em16, including its effects, using premultiplied area sampling. They use the
actual atlas wording `Сменить` and `Исполнить`, not the longer manifest descriptions
that do not appear in the supplied localized atlas. No horizontal squeezing.

## Source-bound admission and fallback

The normal catalog/font validation and source guards still apply. Supplementary
routes additionally require the exact original widget, all immutable widget
bytes, all eight/ten source descriptors, recovered owner instructions, and the
real list/wrapper/caller return chain. The name widgets are `4a2da8` and `4a2f58`,
table `49d970`; commands use widget `4a39a8`, table `49de30`. A copied widget, other
caller, changed geometry/table, or unsupported index stays on the original draw.
In particular, the name owner's special index **10** is not replaced.

The original frame remains untouched: it is a horizontal three-slice with fixed
29px height, not a nine-slice. No RAM edits or state surviving an original DMA
yield are introduced. The existing flush/resume handshake and current per-frame
position/tint/opacity are retained. Failed submission returns to the original
sprite rather than dropping the caption.

## Validation scope

`python -m unittest discover -s tests -p test_native_battle_captions.py` runs
asset-free preparation/fallback checks. Optional `AT1_ELF` and
`AT1_LABEL_CATALOG` inputs exercise the **actual production draw function** with
source-bound retail bytes, a simulated CPU/stack and a submit boundary. These
assets are not distributed by the tests. Set `AT1_SANITIZE=1` on a supporting
compiler to enable ASan and UBSan.

The consumer fixture covers all 26 widget/row combinations, independent flags,
flush/resume, rejected submission, changed sources/stack/widget, invalid index,
watch mode, exhausted budget, alpha bounds, and no guest RAM/CPU mutations.
This is not live battle, full AOT execution, GPU, or game-save acceptance.
Real battle review remains required before enabling either flag by default.
