# Typed native-menu source descriptors

The keyboard coordinator now describes Equipment, Status, Cards and Shop with
one typed registry rather than parallel arrays selected by nested ternaries.
Each `NativeMenuSpec` owns an object size, four lifecycle callback addresses,
and a span of paired `NativeMenuStage { initialize, update }` entries.

The registry contains the same 35 source stage pairs (8/5/5/17). These addresses
are version-pinned native source witnesses, not replacement game logic. Adding
a menu requires an explicit descriptor; an unknown owner has no descriptor and
fails closed rather than implicitly selecting the Equipment shape.

Only structural callback validation moves into this registry. Per-owner entry
and stack provenance, Shop phase and numeric bounds, Cards parent/child scope,
presentation ACKs, Save/Load modes, pointer gates and all other owner lifetimes
remain unchanged. Native stage handlers still execute the original input path.

Validation compares every moved stage pair against the preceding source table
and runs the complete focused coordinator and transform-composition fixtures.
This checkpoint introduces no additional admitted menu, guessed geometry or
source bypass. Formation can be added separately without lengthening the
structural-validation ternaries.
