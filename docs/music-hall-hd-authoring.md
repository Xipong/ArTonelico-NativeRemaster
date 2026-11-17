# Music Hall identity for HD pack authoring

`music_pack_source_index.py --disc disc.at1pak` now includes `music_hall_catalog`:
99 canonical catalog entries, their archive (0), and exact stream member IDs.
It reads the table from the hash-verified private executable inside the disc;
no names, original audio, executable bytes or extracted media are exported.

For example, canonical catalog entry 1 maps to member 5, not member 0 or 1:

```sh
python tools/music_pack_source_index.py --disc disc.at1pak --hall-entry 1 --file 'HD/first.wav' > manifest.txt
```

`--hall-entry` is 1-based original catalog order, **not the currently displayed
Music Hall row**. The game compacts unlocked entries, so a visible row cannot
be used as an identity without its original catalog mapping. Use the JSON
catalog and the exact member when uncertain. `--member` remains unchanged;
using both selectors, an entry outside 1..99, or omitting `--file` is rejected.
The template retains exact full length and original loop points. Validate the
replacement with the native pack checker and source-index report comparison.
This mapping does not enable loops or qualify a replacement's sound.

## Original call-boundary evidence

`test_music_start_identity.py` privately extracts and pins original
0x148298..0x148348. With the actual 121-entry channel table, it executes the
archive-0 lookup/start bridge for every stream member, checking the handle,
archive/member arguments, stream bookkeeping and preserved registers/stack.
The 99 unique Music Hall IDs are independently read from the actual catalog
and confirmed within that tested set. Channel selection does not renumber
members. ASan/UBSan checks the isolated execution.

The StartAfs and flush callees are explicit observers, not fake playback.
This is not the entire Music Hall controller, live queue scheduling, device
playback, audible seam qualification, or proof of unlocked-row availability.
Original generated source and tables exist only in temporary private files;
the test requires `AT1_GENERATED` and `AT1_ELF`, and skips without them.
Experimental source-bound loops remain opt-in/default off. Late fallback after
an unrelated HD prefix can be audible; the test does not remove that limit.
