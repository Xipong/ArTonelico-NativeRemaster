# Music Hall source adapter

`observe_music_source` in the existing Extra source adapter accepts an explicit
lifetime/framework/parent observation and the immutable `MusicRows` snapshot
already used by the coordinator. It returns source object/scope/phase only.
Generation, lifecycle mutation, owner arbitration, draw evidence and presentation
ACK remain in the coordinator. It does not grant an input lease.

The extraction preserves current predicate order, sentinel reads and the optional
map-check boundary used during construction and reinitialization. In the mapped
path it reuses `observe_music_rows` and exact whole-value equality, including
unused entries; it does not revive the superseded parallel-array implementation.
The existing Extra parent observation is still evaluated first. The false-map
path does not evaluate row data or enforce initialized selector shape.

The standalone differential fixture retains the pre-extraction coordinator body
from 2a24c8fe, with its parent observation supplied explicitly. It compares both
map modes over object-byte, stack, table, availability, context and snapshot
mutations, and truncated memory. This tests source predicates, not live playback.
Existing shared original-handler coverage is required before publication.

No new translation unit or staged header is introduced. The existing Extra
header now includes the existing media header; desktop and recipe inventories
already deliver the entire include closure. Mirrors and staging are checked by
the focused test.
