# Title Extra: native navigation evidence

This checkpoint adds tests, not a runtime keyboard owner or mouse surface.
The source is the pinned SLPS-25604 retail executable; private game data is
read only and is not included in this repository.

## Source path

Title action 2 calls `2D438C` from `2D3D04` (return `2D3D0C`). The child
allocates 2608 bytes, saves its caller at +2592, and enters the ordinary
framework at `2D43EC` (return `2D43F4`). It has one phase, with lifecycle
callbacks `2D40D4`, `2D4144`, null, `2D4168`, initializer `2D41C8`, and
update `2D429C`. This is distinct from the parent title owner.

The original initializer creates a seven-row popup at owner+1452, using
resource `895E30`, cell records at owner+2532, and label pointer table
`A39948`. The seven entries are Cards, Reyvateil encyclopedia, Hymmnos
concert, Grathnode encyclopedia, Gallery, Movie theater, and Music hall.
The native dispatch table is `A39964`. These labels identify the source
screen; no localization or visual equivalence is claimed.

The original selector is owner+1480, with the selected row at owner+2510.
The initializer itself enables both confirm and cancel. The update calls
`2BEC40` and reaches `2D42B4` with the native result. Cancel exits the
child; confirm subsequently dispatches the selected gallery function.
The fixture deliberately stops at `2D42B4`, before either dispatch path.

## Focused validation

The shared CPU fixture extracts the complete original initializer plus its
actual popup initialization, binding, activation and positioning helpers.
It checks all seven initialized cell records against the executable's
label table, original position (34,50), dimensions and stack restoration.
All seven starting rows exercise neutral, Up, Down, Confirm and Cancel.
The fade completion is an explicit fixture input; rendering, media playback,
gallery dispatch and persistent saves are not executed.

The future runtime owner must independently authenticate child entry,
parent title origin, framework lifetime, completed draw and presentation
ACK. It must suspend before dispatching any of the seven nested screens.
This test alone does not authorize a broad input fallback or pointer bounds.
