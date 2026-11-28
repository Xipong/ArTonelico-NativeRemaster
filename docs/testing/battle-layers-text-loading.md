# Acceptance route: battle layers, field geometry, text and startup

Use an ordinary Windows PLAYER from the exact source receipt and rebuilt
resource pack, a disposable card, Japanese and Russian packs, matching
input, both 16:9 and original 4:3. Independent original-style comparison
and lossless exact-source captures are needed in addition to CPU/GPU fixtures.

## Current contracts and open symptoms

| Symptom / route | Owner and required evidence |
|---|---|
| Side floor/border/backdrop in first two battles; Qmap foliage, roots and stone/foreground geometry disappear as they approach a screen edge; one-sided grass/bag/tree truncation | [Scene clipping and Qmap ownership](../rendering/widescreen/native-scene-side-clip.md); distinguish whole scanout refusal from a layer missing in a wide frame. Trace descriptor/kind, material lease, TEX0/CLUT, lighting callback, bank/cursor/QWC, side records, offsets, empty frontier and actual accepted draw on adjacent sources. |
| Encounter HUD drops then double frame with offset before returning | [HUD owner](../rendering/widescreen/native-window-hud.md). Fetch exact source and window receipt; whole authored group is admitted atomically before GIF retirement. MOE alpha=129 repair is not evidence of this exact drop→double case. |
| Russian card/status/equipment comparison; guide wrapping, three-digit stats, Back, label style | [Source-bound UI text](../ui/typography/native-ui-text-consumer.md), [battle captions](../localization/native-battle-captions.md); original Japanese style, correct font and source role. Check actual draw/stock retirement separately from committed text. |
| Transition/loading pause, cold/repeated launch, playable first screen, return from battles to field | [New game resource ownership](../runtime/native-new-game-transition.md) and [timing](../rendering/presentation/presentation-timing.md). Compare timing with no audit/readback; distinguish EE/IO stall, repeated picture, new source and display cadence. |

A recorded clip without source/build/input binding cannot assign an
observed missing layer to a particular producer or prove a fix. A corrected
empty-flush/pending-material path does not itself prove all field descriptors
or all texture defects fixed. Use the exact neighboring source IDs after
locating the symptom, not video timestamps.

## Component verification

Из корня репозитория, с обычным C++20 Clang и Python-зависимостями CI:

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_game_source_bindings.py --suite test_instrumentation_composition.py \
  --suite tests/rendering/geometry/test_native_geometry_contract.py --suite tests/rendering/geometry/test_native_scene_side_clip.py \
  --suite test_new_game_readback_source.py --suite test_text_font_validation.py \
  --suite test_native_help_layout.py --suite test_native_packet_transport.py \
  --suite test_native_source_presentation.py --suite test_pr2_resource_composition.py \
  --suite tests/rendering/geometry/test_qmap_atlas_transport.py --suite tests/rendering/geometry/test_field_camera_source.py \
  --suite tests/ui/test_alternate_caption_flush.py \
  --output /absolute/new/validation-directory
```

Изменение списка hooks в build driver требует нового AOT receipt.
Сборочный и упаковочный протокол проверяется отдельным свежим прогоном:

```sh
python -B tests/run_portable.py --compiler clang++ --aot \
  --suite test_native_slice_pipeline.py \
  --output /absolute/new/build-validation-directory
```

Исторический retained-cache case требует отдельного замороженного
Windows archive/toolchain. Его отсутствие явно отмечается как skip;
новый сгенерированный код не выдаётся за исторический архив.

GPU-runner запускается отдельно с настроенными `AT1_LINUX_WGPU_ROOT`
и `VK_ICD_FILENAMES`, как в workflow, и существующим каталогом объектов:

```sh
mkdir -p /absolute/new/qmap-validation-directory
chmod 700 /absolute/new/qmap-validation-directory
AGENT_OBJ_DIR=/absolute/new/qmap-validation-directory \
  python -B tests/run_qmap_apron_wgpu.py --authored-suffix
```

Keep this separate from the portable CPU total. Software Vulkan does not substitute for a hardware Windows gameplay run.

`rendering-components.yml` запускает тесты, включая отдельный
capture-cache control-flow test. Изменение переводов также запускает
этот workflow. `summary.json` различает passed, failed и skipped;
отсутствие retail-входа не считается подтверждением исходного пути.


## PLAYER evidence

- Request `build-receipt.json` of the affected build and F9 report after
  a reproducible field cut. `reports/<timestamp>_<frame>/info.txt` records
  frame/command; `log.txt` and successful state/card/input capture identify
  the route. Record selected packs and MOE `texture_fixes`.
- Use `--scene-audit FIRST,LAST`, repeated `--present-frame N`, pre-created
  `--present-dir` inside user-data; `AT1_QA_ENCOUNTER_KICKS=FIRST:LAST`
  adds admission/refusal and GIF retirement observations. Five neighboring
  sources often suffice. F9 `picture.png` uses `gs::display`; the
  successful drawable `present_*.ppm` is the right side-area evidence.
  `tools/probe_portable.py` archives native.log, metadata and lossless PNG.
- Run both battles through one action/turn change, exit to field, open cards,
  status and equipment comparison, and independently cold/warm launch
  through first controlled screen. Inspect both side areas continuously.
  Run timing separately and confirm normal pace, input and continuation.
  Exact-source and normal PLAYER requirements:
  [renderer validation](native-player-baseline.md).

No ordinary Windows route may be marked accepted solely from a component
pass, and the old recording's symptoms must not be asserted closed without
a matching live owner and image.
