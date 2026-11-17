# Title source-session lifecycle component

`at1::source_ui::SourceTitleSession` encapsulates the title adapter's object/entry identity and ready/child-pending state. It exposes named lifecycle operations instead of unrelated mutable coordinator fields. It is a source-adapter component, not a native input permission or guest-compatible UI API.

The interface separates entry reset, identity assignment, initializer readiness, child suspension/return, and final exit. `begin` deliberately preserves readiness/pending flags, matching the old assignments; the validated entry caller resets them first. `end` deliberately leaves child-pending true while clearing identity and readiness. `reset` clears all four fields. Operations do not infer source validity or create a presentation lease.

Source addresses and phase/stack/caller checks stay in the adapter. Generation advancement/overflow cancellation, framework lifetime, draw collection and render acknowledgement remain coordinator responsibilities. The original source handlers, supported menus and action dispatch do not change. The class has only standard C++ dependencies and no CPU/RAM access. Mirrors and runtime staging include its header; no new translation unit or linker list is introduced.

The differential test compares the exact old assignments against 597,871 state observations across every sequence up to six operations, including zero/max identity values, repeated suspension/return, readiness changes and end/reset. Existing actual title/Extra/Load handlers and all shared producer tests remain in the regression suite.
