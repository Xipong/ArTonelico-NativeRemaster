# Retire native image matches before hot-load EE mutation

A loaded state can restore older instruction RAM while a dispatcher instance
still names a later native image. Rotating spot checks can see the unchanged
entry/early instructions and execute the wrong body until reaching a changed
word. Guest FlushCache is not executed by a host state load.

The production fix is deliberately small: after format/native-resource
preflight and the EE section tag, and before restoring CPU/RAM, a loading stream
invalidates window-instance matches. Compiled modules are retained. Saving and
an early rejected load do not invalidate them. Clearing before mutation also
prevents a stale future-image match after a truncated input fails later; it does
not make the existing whole-machine load atomic or promise a usable machine
after any failed load.

`tests/test_ee_hotload.py` exercises public `save_state`/`load_state`, actual
EE CPU/RAM serialization, kernel/hardware state, native module dispatcher and
OS file replacement. Two synthetic programs have identical entry and early
NOPs but different final delay-slot instructions. It covers A→B execution,
A/B hot restores, no invalidation on save/early bad magic, and a truncated tail
that fails after instruction RAM has been restored. Pre-fix code fails two
checks; patched code passes including a source-bound UBSan run with
`AT1_EE_SANITIZE=1`. Existing FlushCache's 12 cases and pending-IRQ checks
also pass against the patched production system.

Explicit scope: unrelated devices have fixture state sections and optional
native UI/resource features are disabled by fixture boundaries. This is not
cross-version whole-game save compatibility or a Windows/gameplay run. The
existing EE cache and pending-interrupt contracts remain separate regressions.
No production state framing/version changes and no game assets are introduced.

## Related donor assessment

The movie-pacing change in ps2-native-recomp `3b2b2957` suspends forced picture
holds temporarily after IPU decode activity. AT1 is not in the current built-in
pace list (only HSX, SLUS-20592); absent an explicit override the hold is off.
Therefore no default AT1 benefit is established. Import is deferred until an
AT1 run with explicit pace > 1 demonstrates the need, with movie exit and
save/load timing tests. It is not a native-rendering improvement by itself.
