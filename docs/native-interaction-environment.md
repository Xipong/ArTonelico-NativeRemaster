# Native interaction environment value

`at1::input::InteractionEnvironment` is a native, standard-C++ value describing effective input availability, layout mode, and viewport revision. It has no source addresses, CPU, RAM, game types, renderer implementation or transport dependency.

The coordinator now compares this value in `set_environment` and reads it wherever it previously used three unrelated fields. Effective availability is still exactly `focused && !external_overlay && revision != 0`. A change in effective availability, layout mode or revision still revokes the previous owner and advances the epoch. The order of revoke, owner clear, epoch advancement and final state assignment is unchanged, including overflow behavior.

Raw focus/overlay changes that leave effective availability false do not introduce new invalidations. Layout and revision changes still invalidate even when input is unavailable. No new screen, device, control, or aspect mode is admitted.

The standalone ASan/UBSan test exhaustively compares 786,432 three-request transitions with the original field-assignment/change predicate across every boolean combination and eight revision boundary values. It also checks default state, getter values, mirrors and runtime staging/receipt closure. Existing source-handler and producer regressions cover integration. This is a common native policy boundary, not a PS2 compatibility interface.
