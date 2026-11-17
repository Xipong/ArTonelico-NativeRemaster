# Player settings write integrity

The canonical `player.ini` writer keeps the original file in place until a
same-directory temporary file has been completely written, flushed, and
successfully closed. A reported close failure now prevents replacement on
both POSIX and Windows; close is not retried because the descriptor may
already have been released.

POSIX partial writes are completed rather than rejected outright. Interrupted
writes retry at most 16 consecutive times, so a persistently interrupted write
fails instead of hanging the settings UI. Zero-byte writes, write/flush/close
errors, and rename errors reject the save and clean up the temporary file
where the operating system permits. The settings transaction already surfaces
save exceptions; no new settings values, defaults, or audio behavior change.

The regression injects faults only in a test copy of the production helper.
It checks existing and absent destinations, complete/short/interrupted writes,
write/flush/close/rename failures, original byte preservation and temporary
file cleanup under ASan/UBSan. Windows close-result handling is source-reviewed,
not a Windows filesystem acceptance test. This does not add a cross-process
lock or promise directory durability after sudden power loss.

Saving an opened player-settings transaction rechecks its expected values after
flushing/closing the temporary file, immediately before replacement. A settings
edit observed during that flush now refuses Keep, preserves the external file
and restores the live preview through the existing rollback owner. The focused
ASan/UBSan regression injects that edit at the real writer's POSIX fsync boundary.
As with keys.ini, the final check/replace interval is not a cross-process CAS.
