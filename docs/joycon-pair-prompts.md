# Adaptive prompts for SDL paired Joy-Cons

SDL reports a combined Nintendo Joy-Con pair as a distinct controller type.
Previously the host recognised only Switch Pro, so a valid pair always reached
`unknown_pad` and retained the original game symbols. The host now accepts the
paired type into the existing Nintendo prompt family.

The pair follows the same SDL button-label hint contract as Switch Pro:
label mode displays A/B; positional mode displays B/A for the unchanged logical
confirm/back actions. This matches SDL's combined driver opening its Switch
children and the Switch driver's `RemapButton` path. No controller mapping,
pairing setting, device assignment or game button mask is rewritten.

Individual left/right Joy-Cons deliberately retain unknown-device fallback.
Their horizontal/vertical modes and printed controls need a separate verified
contract; a single Joy-Con is not silently treated as a full paired controller.

`tests/test_joycon_pair_consumer.py` creates a real SDL virtual controller with
Nintendo's paired VID/PID (057e:2008). SDL itself reports the paired type. Four
actual SDL A/B button events exercise `GetType -> family -> Activity -> snapshot
-> native label/geometry` under both hint modes, plus keyboard return,
disconnect and single-controller fallback. This tests SDL event delivery and
the production prompt consumer, not physical hardware or live gameplay.

Reference implementation inspected: official SDL 2.32.10 sources
`src/joystick/SDL_joystick.c`, `hidapi/SDL_hidapi_combined.c` and
`hidapi/SDL_hidapi_switch.c`. The compiled test requires SDL 2.24+ development
headers/library for the extended virtual-controller descriptor.
