# Source-bound Save overwrite keyboard

The existing Save/Load stack and singleton identity remain mandatory. Slot
phase 2 stays supported. The only additional admitted prompt is Save mode 3,
phase 10, message 17, with its original initialized and visible two-choice
popup at object+308. Load, formatting, error messages and I/O progress are not
newly admitted.

## Original source evidence

The exact retail table at A4131C maps phase 10 to 30A324. Selecting an occupied
slot from phase 2 changes to phase 10 at 30A098; transition code 30A900→30A92C
assigns message 17. Other phase-10 causes can use different messages and remain
closed here. The original popup initializer 309984 constructs template 417C30,
two entries in one vertical column, with records at object+1388. Original strings A79A38 and
A79A40 are はい and いいえ. The initialized selector dimensions, selection,
enable bit, visible alpha and exact record identities are checked.

Mode and phase are part of the immutable draw/ACK identity. Switching from
slots to the prompt or back requires a new successful presentation; a draw
captured before a phase change cannot authenticate the new screen. No pointer
geometry is inferred, including in widescreen/aspect fallback.

## Focused native proof and limits

The fixture initializes the selector with original 11E6D4, 11F3FC/11F420
and popup activation 2BEB6C, rather than assuming navigation flags. It then
executes the complete original 309934..309984 popup consumer,
including its call to original 2BEC40/11E830 and its return mapping: selected
No maps confirmation to result 2. Neutral, Yes, No, cancel and Up/Down selection changes in both directions
are exercised. Original navigation returns 4; neutral returns 5.
The original result and fade fields may change, but the surrounding Save state
machine and save writer are never executed. No save files or game inventory
are modified. Tests also reject incorrect mode/message, malformed/hidden
popup state, inherited ACKs and stale phase draws, alongside every existing
owner regression. This is not a full save/reload playthrough or visual review.
