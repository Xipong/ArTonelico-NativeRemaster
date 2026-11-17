# Reyvateil deeper input prerequisites

This private-input test executes complete original stage-2, stage-4 and stage-5
update functions, plus the stage-4 initializer, extracted only at test time from
the exact pinned retail AOT. No game bytes, resources or saves are committed.

For all 65,536 button masks in each of stages 2 and 4, Cancel takes precedence.
Stage 2 otherwise accepts Triangle to request stage 3 (including its transition
flag); stage 4 ignores other buttons. The original cleanup calls and return
values are checked, not replaced by a new implementation.

Stage 4 initialization maps actor ordinal 0/1/2 to actor IDs 1/2/7 and enables
its actor display. These display/helper endpoints are captured, not rendered.
Stage 5 reads the current row from its list cache and requests resource
`67 + cached ID` only when different from the requested resource. It updates
name/stat template fields and closes only on original selector result 2.
48 authored valid-cache cases check that mapping and same-resource behavior.

The stage-5 list selector, metadata helpers, image loading, template fades and
heading/actor widgets remain explicit capture-only boundaries. This does not
prove unlock availability, row reachability, real image pixels or keyboard
ownership. No runtime owner is enabled by this prerequisite. In particular,
stage 5 has the previously qualified Square-hidden overlay and needs separate
visible-image acknowledgement before any future native keyboard admission.
