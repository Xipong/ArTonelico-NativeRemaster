# Recipe desktop receipt validation

The recipe instrumenter's desktop profile already hashes the complete desktop
adapter inventory **plus `at1_shop_pointer.hpp/.cpp`**. The Windows build driver
previously sent that receipt to the ordinary desktop inventory validator, which
rejected the extra Shop pair with `pointer adapter source binding set drift`.
This happens before staged-file reads or compilation; it is not an arithmetic,
renderer, gameplay or compiler defect. It predates the input-history refactor.

The build driver now passes its selected transform mode explicitly. Only the
`recipe_pointer` desktop profile accepts its existing Shop pair, and it requires
the recipe receipt format and desktop flag. EVD, ordinary desktop and menu
keyboard inventory rules are unchanged. Missing files, symlinks, changed hashes,
extra source keys and unknown profiles still fail. No source producer, staged
source bytes or game behavior are changed.

`tests/test_pointer_receipt_profiles.py` executes the real recipe receipt builder
and hashes synthetic source files, then checks the actual staged validator. Only
ELF binding and generated-source transformation are isolated; no retail assets or
generated game code are embedded. The original validator was separately observed
rejecting that actual produced receipt. Regression coverage also verifies the
unchanged pointer/keyboard profiles and all failure cases. This is a focused
tooling check, not a full Windows build or proof that every later build stage is
already correct. A broader shared dependency manifest remains separate work.
