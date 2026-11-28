# Adding native code: connected extension points

Start with the boundary whose existing consumer already owns the operation.
The table identifies concrete consumers in the current source tree; their values
can also feed project-owned native code. Keep admission, lifetime and publication rules when
adding a fix, another source or a UI consumer.

The [native subsystem ownership map](native-subsystem-owners.md) defines the
shared resource, geometry, material, recipe, text, canvas, input, presentation
and simulation owners. Put reusable behavior there; source adapters retain
authentication, guest-state continuation and publication receipts.

## API, consumer and ownership

| API | Real consumer | Ownership and limits |
| --- | --- | --- |
| `native_music::PcmSource` and `GamePcmReplacement` | `configure_game_lossless` in `native_lossless_game.cpp` registers the callback with the existing game audio hook. | Borrowed source and adapter must outlive registration; configure with EE stopped. Serialized producer, 48 kHz planar PCM16 stereo, at most 8192 frames/read. Game admission requires archive 0, exact duration/loop identity and source revision; the game hook owns final staged PCM publication. |
| `native_music::LosslessStream` | `native_lossless_stream.cpp` reads `PcmSource` into the qualified CRI session. | Borrowed session/source; one serialized producer. Each `pump()` prepares/submits at most 256 frames. Queue refusal and pause retain the pending block; revision change or lost ownership revokes it. The caller supplies the clock; no file reads belong in a device callback. |
| `at1::input::PortGate` | `upstream/runtime/host/window.cpp`, through `at1_host_input.hpp`, gates controller delivery. | One state per port. The host supplies physical Select, neutral controls, focus/menu permission and wrapping milliseconds. Suspension discards pending taps and requires physical release; detach resets Select state without releasing suspension. |
| `source_ui::observe_music_rows`, `observe_movie_rows`, `observe_gallery_rows` | `native/at1_desktop_pointer.cpp` captures initializer observations and checks later snapshots. | Read-only bounded RAM views; capacities 99/23/60. Returned labels are guest addresses. Media IDs participate in identity; the coordinator still owns source lifetime, presentation acknowledgement and input admission. |
| `source_ui::item_list` | `native/at1_items_pointer.cpp` and `native/at1_recipe_pointer.cpp` decode the same source list format. | One bounded decoder, highlight/subframe witness and row geometry for both menus. Each adapter retains its own source binding, item-ID checks, action setter and lifecycle. A changed highlight subframe revokes stale clickable rows. |
| `at1::text_flow::plan` | `plan_layout` in `native/at1_text_overlay.cpp` supplies decoded, measured tokens. | Owned result, atomic refusal, complete source bytes plus inserted `CR`. Limits: 20 lines, 255 ordinary operations, 254 columns/line, 4096 bytes. Adapter retains heap, typewriter, geometry and publication ownership. |
| `at1::utf8::next`, `decode`, `sanitize` | `native/at1_texture_labels.cpp` and `upstream/runtime/host/quickmenu.cpp`. | Scalar boundaries; `next` consumes one byte on malformed input. `decode` has an explicit scalar limit and atomic output. Captions retain their 120-scalar/font-domain admission; decoding a scalar does not supply a glyph. |
| `at1::dds::Layout`, `View`, `File` | `at1::hd::parse_dds`, CPU `decode_texel` and `Consumer::lookup` in `upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp`. | `View` borrows base-level words; `File` reads into caller-owned storage after budget admission. DDS admission checks BC1/2/3 or RGBA8/BGRA8 UNORM, header dimensions at most 8192 and declared mip extent; file intake is at most 128 MiB. Cache leases, LRU and publication remain in the HD consumer. |
| `at1::hd::Consumer` payload ownership | Localization preparation, synchronous intake and background completion in `upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp`. | Equal immutable base bytes share one CPU budget charge across selected layers. Hash lookup is followed by full byte equality; image key/source/format/geometry/style remain independent. All aliases must release their leases before the shared payload can be evicted; GPU residency does not pin it. |
| `at1::pc_settings::View`, `Page`, `build`, `russian_line` | `decorate_page` and `pc_line` in `native/at1_system_menu.cpp`. | CPU-free strings from the unchanged `HostView` transport. Seven rows and 30 source glyphs; host errors/countdown override help. The host settings session owns preview, save and restore; font/fallback and input owners remain in the adapter. |
| `tools/instrument_scene_units.py` transforms/inverses | `tools/instrument_resource_units.py` composes scene registry, actor capture and sprite hooks. | Exact original AOT bodies/entries are pinned; the resource stage also validates ELF bindings. Original fallthrough/resume code remains. Native runtime guards own acceptance, CPU/cycle retirement and source lifetime. |
| `at1_qmap_atlas::source`, `source_shading`; `at1_native_fog::shade` | `field_side::capture` in runtime `at1_qmap_atlas.hpp` serves both sides and Qmap types 50/51. | Resolve the actual descriptor/record owner and evaluate authenticated light/color policy read-only. Preserve source light order and EE arithmetic. Eight RGB callbacks are native; unsupported callbacks refuse capture. The authenticated ninth gamma callback is admissible only at fog 255, where its RGB cannot contribute. No map-specific descriptor, handle or fixed-color fallback. |

## Subsystem dispatch tables

Finite command and format inventories live beside their native consumers. Each
table owns one domain; adding an entry does not grant a source lifetime, a new
rendering admission or permission to bypass a source-instruction check.

| Domain | Table and owner | Consumers and preserved contract |
| --- | --- | --- |
| Desktop menu hooks | `Coordinator::menu_keyboard_observe::sites` in `native/at1_desktop_pointer.cpp` | 101 sorted PC/instruction/observer entries. One binary lookup authenticates the source word before dispatch. Shared Gallery/Reyvateil window hooks select the current owner; unknown or changed instructions still cancel the session. |
| Framework menu drawing | `native_menu_specs` in `native/at1_source_menu_registry.hpp` | Eight owners share callback/stage and draw-completion metadata. The coordinator still validates the live object, registers, stack, parent scope and acknowledged frame. |
| PC settings | `command_dispatch`, `page_command_dispatch` in `native/at1_system_menu.hpp`; `adjustments` in host `window.cpp` | Stable transport IDs select command category, input policy and navigation target; seven pages select rows; six numeric edits select a `Video` member and its choices. ID 34 stays retired. Preview, rollback, persistence and page availability retain their existing owners. |
| Audio observations | `trace_points` and `loop_capture_points` in the corresponding `native/at1_audio_*.inc` fragments | 24 trace points own call/result ABI and poll policy; eight capture points own the handle/register and boundary flags. The ordered loop mapper and PCM replacement lifecycle are unchanged. |
| HSE wave author | `wave_dispatch` in engine `effect_modes.hpp` | Nine source modes select horizontal/vertical bands and unsigned subtype admission through one bounded lookup. Mode 10 admits subtypes 0/1; mode 5 retains its separate composite author and continuation ABI. Recipe planning and graph-cut admission use the same route. |
| DDS intake | `format_dispatch` in `upstream/runtime/runtime/src/gs/gpu/at1_dds.hpp` | The five existing format IDs own FourCC/DXGI/mask admission, mip block sizes and diagnostic names. Scalar texel decoding retains the existing raw alpha and channel arithmetic. |

Dense IDs use checked array indexing; sparse PC inventories use sorted lookup
with compile-time uniqueness checks. Source hook inventories in the Python
instrumenters retain their ELF/AOT authentication purpose. The dispatch tests
cross-check those independent inventories and execute the actual consumers.
Small arithmetic branches, priority/lifetime state machines, the existing AOT
dispatch and event width tables keep their current implementations.

CI runs DDS checks in `components`, settings/audio/registry checks in
`native-boundaries`, and the source-bound HSE and desktop hook checks in
`native-aot`. These establish CPU/source behavior; Windows PLAYER gameplay
acceptance remains the separate project gate.

## Source and delivery boundary

Source adapters under `native/` are consumed directly, including by the
SOURCE closure. Host consumers and runtime-only implementations (including
PCM under `runtime/src/iop/`) remain with their existing source owners.
See the [canonical source check](native-only-pipeline.md#от-исходников-до-исполняемого-файла)
before changing a build or package boundary; do not recreate retired copies.

Source-bound hook changes must update the affected real consumer,
build/package/source-export inventory and transform receipts.
Resource instrumentation uses `tools/resource_profile.py::adapter_sources`;
input uses `tools/input_source_profiles.py`; text uses
`tools/instrument_ui_text_units.py`. Retain every required private
header/fragment and the exact source instruction/asset binding. Do not
reuse a prior receipt for changed inputs. The shared resource receipt
`at1-resource-instrumentation.json` identifies adapter, input/output
hashes and hook sites.

## Targeted verification

Run only the rows affected by the change, using `python -m pytest` from the repo.
These tests exercise boundaries and consumers with explicitly bounded inputs.

| Changed area | Existing tests under `tests/` |
| --- | --- |
| PCM source/game adapter | `tests/audio/test_native_music_source.py`, `tests/audio/test_native_music_source_block.py` |
| CRI stream scheduling | `tests/audio/test_native_lossless_stream.py` |
| Input and source media rows | `tests/input/test_input_lifecycle_cpu.py`, `tests/input/test_host_input_lifecycle.py`, `test_source_media_rows.py` |
| Shared Items/Recipe rows | `test_native_items_pointer.py`, `tests/input/test_native_recipe_pointer.py`, `tests/input/test_items_desktop_pointer.py`, `tests/input/test_recipe_desktop_pointer.py`, `tests/input/test_input_source_profiles.py` |
| Text layout/Unicode consumers | `tests/ui/test_native_text_flow.py`, `tests/ui/test_native_utf8.py` |
| DDS parsing and real intake | `tests/rendering/textures/test_native_dds_codec.py`, `tests/rendering/textures/test_lossless_dds.py`, `tests/rendering/textures/test_texture_overrides.py` |
| PC settings model/host session | `tests/ui/test_native_pc_settings_model.py`, `tests/ui/test_system_settings_host.py`, `tests/ui/test_system_advanced_settings.py`, `tests/ui/test_system_audio_settings.py`, `tests/ui/test_content_pack_settings.py`, `tests/ui/test_settings_recovery.py` |
| Menu hook dispatch and draw contracts | `test_menu_registry_components.py`, `test_menu_keyboard_instrumentation.py`, `tests/input/test_desktop_pointer_coordinator.py` |
| Audio observation dispatch | `tests/audio/test_audio_trace_modules.py`, `tests/audio/test_native_music_loop_capture.py` |
| HSE wave mode dispatch | `tests/rendering/effects/test_hse_effect_inventory.py`, `test_effect_recipe.py` |
| Scene hooks and source delivery | `tests/rendering/geometry/test_native_scene_registry.py`, `test_scene_capture.py`, `test_scene_delivery.py` |
| Qmap source ownership and shading | `tests/rendering/geometry/test_native_fog_callbacks.py`, `tests/rendering/geometry/test_qmap_atlas_transport.py`, `tests/rendering/geometry/test_qmap_field_scratch_capture.py`; `run_qmap_apron_wgpu.py` for actual GPU pixels |

For scene AOT differential tests, supply `AT1_GENERATED` with the original units
and `AT1_ELF` with the accepted ELF. A skipped source/device-dependent test is
recorded as skipped. DDS sanitizer cases use `AT1_HD_SANITIZE=1`; the text/model
fixtures already compile their actual consumers with ASan/UBSan.

## Adding a source-bound scene hook

Use the scene module's transform/inverse pattern and compose it through the
resource instrumenter. Bind the whole affected AOT body, entry dispatch and
relevant ELF/caller instructions before introducing a native call. Exercise the
inverse against the original bytes and the refused/low-budget/resume paths.
`instrument_resource_units.py snapshot` writes the input binding;
`apply` consumes validated input into a fresh, non-overlapping output directory.
Keep generated AOT as reproducible output of that stage. Capture hooks provide
observations; a registry query preserves its original allocation/lifecycle owner.

## Detailed contracts

- [Native music sources](../audio/README.md)
- [Native media menu observations](../input/core/native-pointer-ui.md#follow-a-click)
- [Native text flow and Unicode intake](../ui/typography/native-ui-text-consumer.md#layout-and-control-grammar)
- [Native DDS codec and intake](../content/textures/hd-textures.md)
- [Native PC settings view model](../ui/settings/native-pc-settings-model.md)
- [Native live scene actor queries](../rendering/scene/native-scene-capture.md)
- [Native Qmap side geometry and shading](../rendering/widescreen/native-scene-side-clip.md)
