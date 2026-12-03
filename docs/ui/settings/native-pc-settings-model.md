# PC settings

Open **Options → PC Settings** at the title, or **System → PC Settings** during play. Both open the same page in the original System skin, underneath the Stereo card. Up/down selects a row; left/right adjusts a value. Enter, Space or a click opens a page. Esc saves edits and returns to System. The Back row, controller Cancel and right-click go back. Back returns one level and keeps your unapplied edits when you visit another page. Back from Basic discards the draft; during a live preview, Back always restores the previous settings. The wheel adjusts values, not page links. The area below the list shows help and transaction status.

## Context and actions

| Page | Choices |
| --- | --- |
| PC settings | Screen, Audio, Controls, Game, and Content packs when applicable. Only available actions are selectable. |
| Screen | Window resolution (read-only desktop size in borderless fullscreen), fullscreen, internal render scale, output FPS cap and motion interpolation. Scale is 50–200%; 100% draws at output resolution. Interpolation defaults to Off and can also request 120, 144, 165, 200, 240 or 360 Hz where motion data is available. Neither the cap nor interpolation changes game speed. |
| Game | Aspect ratio (original 4:3 or match window where supported), language and cursor size. |
| Audio | Playback device, background sound, and Original/Installed soundtrack when available. |
| Controls | Edit keyboard bindings; Back returns to the PC settings list. |
| Content packs | Texture and soundtrack source selection. Hidden when the active `resource_pack` manifest owns both choices. Installed Q38 wall textures are selectable here when no custom texture pack overrides them. |

Present mode, frame queue, audio timing mode and audio buffer remain configuration/command-line options; they aren't player menu items. Opening, saving or canceling the menu does not reset them.

Adjust BGM and sound effects in the original Options/System rows. They take effect through the game's audio settings and follow its save/load behavior, not the PC settings preview. There is no master volume control in the PC page. A `master_volume` value below 100 saved by an older build still attenuates the whole mix at launch. To check the original controls without this trim and without changing the INI, start with `--master-volume 100`.

- **Save for restart**: when all edits are launch-only, confirm once to save. This includes aspect, language, wall textures, soundtrack, content packs and audio output. `*` means *different from this launch*, even after saving. The Apply row is absent when there is nothing to save.
- **Preview for 15 s**: when any choice changes the running game, Keep saves the selection; Cancel, focus loss or timeout restores the previous live values without saving. While previewing, you cannot edit or switch views. Mixed edits take effect at their respective times. A resolution edit saves both dimensions with `profile=custom`.
- **Retry restore**: a failed transition or failed Keep does not commit. Restore successfully before returning to play or loading a state. If the settings file changed externally, reopen the menu instead of overwriting it. Waiting, host errors, save results and the countdown take precedence over help.

Cold start and live Apply use the same extent check for the configured scene and original 4:3 output, including the aligned scene copy buffer. An unsupported target is refused before renderer setup or before the live change; the game does not silently lower quality. With a 128 MiB storage binding the production initialization fixture rejects 4096×2304 at 200% (144 MiB) and accepts 3840×2160 at 200% (126.56 MiB). This is a limit check, not a frame-rate estimate.

## Command ownership

`native/at1_system_menu.hpp::command_dispatch` owns each transport command's
route, pointer adjustment policy and navigation target. The host bridge and
native page use the same descriptor; command IDs retain their numeric values,
including the unusable retired slot 34. `at1::pc_settings::layout` builds exactly the actions available on a page; the native selector, labels, artwork and click targets all use its count and order. The host's numeric adjustment table associates
each homogeneous draft edit with its `Video` member and existing choice list.
Preview, Keep, Cancel, content selection and device ownership remain explicit
operations in the existing transaction. Unknown IDs cannot select a row, edit
a field or write settings.

## Editable text

Copy [the sample](../../../localization/pc-settings.lang) to `user-data/pc-settings.lang`, or place it beside your profile's `player-settings.ini`. Restart to load it. A missing file uses the cold-start locale: Japanese on a Japanese launch, the Russian-opening face and captions on that route. Changing Language in the menu does not change the current page's locale until restart.

Keep the version header and save as UTF-8. Value rows use a colon followed by a space to align their columns. Keep each named field (for example `{width}`, `{seconds}`, `{hz}` or `{pending}`) exactly once in its own format; fields can move within the line. Write literal percent signs as `%` and braces as `{{` or `}}`. Edited text supports printable ASCII and Russian letters including Ё and ё; this file does not add glyphs to the font.

Missing, invalid, duplicate or overlong entries use the built-in line **in the current locale**; unknown keys are ignored. On a Japanese launch, editing one caption does not translate other rows. Japanese uses the retail glyph bank; a Cyrillic edit uses the PC family's matching 24px tile. The file changes captions, not saved values or control IDs.
