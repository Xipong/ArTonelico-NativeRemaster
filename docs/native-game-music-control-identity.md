# Original game music control identity

The admitted game bridge at `0x148348` selects original handles from four slots.
It compares its archive selector with the slot's stored archive and compares its
member selector with the stored member, unless the member selector is `-1`.
That wildcard selects every matching archive slot, not all streams globally.
For each match, mode 0 calls the original stop boundary (`0x3a7968`); mode 1 or 2
calls the original pause boundary (`0x3a96b0`) with respectively 1 or 0. Unsupported
modes do not dispatch either control. One original flush follows the scan even
when no slot matches. The record fields are not rewritten by this selector.

`test_music_control_identity.py` executes that hash-pinned original slice with
60 combinations of mode/archive/member and four supplied distinct handles. It
covers duplicate archive/member pairs, a different archive with the same member,
exact and missing members, wildcard selection, and invalid modes. It checks
ordered downstream handle/operation pairs, one flush, unchanged slot records,
stack restoration and preserved callee registers. Removing wildcard recognition
must fail the expected-call-count assertion. The ELF profile is verified before
extracting the private slice; original generated instructions stay in a temporary
directory and are not repository test data.

This extends the separately qualified archive/member start bridge. These are
**call-boundary observations**, not execution of the downstream stop/pause/flush
implementations or the IOP/SIF transfer. Test slot records are supplied, not a
capture of a live game's AFS producer. No audio is started by this test.

A future `LosslessStream` binding must match the original handle *and* source
identity/generation. A Music Hall row index or member ID alone is insufficient:
multiple handles can select the same cue and one handle can be reused. A wildcard
control cannot revoke unrelated archive ownership. The existing session token
and catalog revision do not by themselves establish that game-to-session link.
Until that link and transport handoff are qualified, the original route remains
active; this checkpoint installs no control interception, SIF owner or parallel
HD player. Existing game PCM replacement and default-off loop policy are unchanged.

Run with private `AT1_GENERATED` and `AT1_ELF`; missing inputs explicitly skip.
The small fixture uses ASan/UBSan, not a game build. In ptrace-based sandboxes,
set `ASAN_OPTIONS=detect_leaks=0` (LeakSanitizer cannot run under ptrace).
