# Original ADX loop history helper closure

`test_native_music_history_aot.py` extends the original completion/publication and
intro/repeat callback fixture. The old fixture's two semantic history-copy stubs
are replaced with eight pinned original slices: 3a2698/3a26b0 → 398d80/398dc0 →
3abfb0/3abfd8 plus 3ac000/3ac010. Both original generated source and executable
instruction bytes are hash checked. Neither is embedded in the repository.

The actual intro callback captures four signed prediction histories and three
16-bit encryption-state fields. Each repeat callback restores all seven after
intentional corruption. Distinct signed edge values make channel order, older
versus newer prediction and sign-bit preservation observable. Tests retain
original completion, ring publication, loop source accounting, mode 1/2/3,
v3/v4, WAV and available FLAC, plus binding/fallback fault cases. Wrong loop-start
and misrouted predictor mutations must fail. Runtime code is unchanged.

This closes the history-copy helper assumption in this source-bound fixture.
Its decode jobs/queue availability are still supplied contracts, not a running
game. The separate real-disc seam test establishes PCM equality for one track
with supplied saved history; combining these offline facts is not a witnessed
live controller capture, device/listening test or automatic loop qualification.
Game replacement loops remain opt-in and default off.
