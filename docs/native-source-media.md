# Native media menu observations

`at1_source_media.hpp` turns the retail Extra menu's compact source tables into
typed native values. `observe_music_rows` returns the visible row count and
each Music Hall row's original ordinal, label address and track ID. It validates
the unlock list, compact indices and actual UI cell records together.

`observe_movie_rows` returns each Movie Theater row's ordinal, label, video,
music and sound IDs. The original always-available first row and the unlocked
rows preserve their exact ordering; all three media IDs participate in identity.

`observe_gallery_rows` provides ordinals, label addresses, image resource IDs,
types and source tail words. Always-available type-1 entries and unlocked
entries share the original compact ordering; signed-invalid resource IDs are
refused. The coordinator obtains its selected image ID from these native rows.

The desktop coordinator captures the returned values at the real initializer
hook and compares later observations with that snapshot. The normal
framework/lifetime/render-acknowledgement checks still own input admission.
Native consumers can use the typed snapshot without copying the source's
offset arithmetic. A changed media ID invalidates the existing owner identity
even when the visible label stays the same.

CPU tests cover compact ordering, full capacity, changed identities and
malformed/truncated source buffers. The header performs no allocations, writes
to guest RAM, media playback or input dispatch.
