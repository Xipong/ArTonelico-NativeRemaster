# Original Shop Buy/Sell root mouse

Extends the existing source-owned two-choice surface to Shop phase 1 only.
The original initializer `2dbeb4` installs template `417c30`, two choices
from `a3c800`, and mappings 0/1. The original phase-1 draw dispatch selects
`2dbd10`, which renders the same widget with return `2dbd1c`. Existing capture
therefore still requires both original type25 rows and successful frame ACK.

Root input has a distinct updater `2dbfd0` and selector continuation `2dbfe8`.
It does not require an item selection, inventory list or quantity widget: those
are not initialized until later phases. Other phase-dependent snapshot checks,
source lifetime, labels, result mappings, opacity, viewport, native-pad priority
and one-shot original setter/consumer remain enforced. Buy/sell confirmation
phases 7/14 retain their item and full quantity/price identity checks.

The isolated CPU fixture executes the original root consumer across its
unit0076/0077 boundary. Buy selects phase2; Sell phase9; native cancel phase16.
It stops at the phase transition before those initializers. It tests every
selected/target combination with deliberately absent item/quantity state, stale
presentation/state negatives, eight post-focus invalidations, four whole-CPU
setter ABI cases and repeated identical ACK. No transaction or user
save is touched. Widescreen root remains closed, like other Shop pointer modes,
until complete visible-layout and object-overlap proof is available.

Run `tests/test_shop_root_desktop.py` with the same private ELF/AOT environment
as the Shop confirmation fixture. This is source/CPU acceptance, not a live
Windows or GPU screenshot result.
