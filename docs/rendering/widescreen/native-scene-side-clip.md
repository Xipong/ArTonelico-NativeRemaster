# Пол, Qmap и боковая геометрия

[Карта проекта](../../PROJECT_MAP.md) · [Общее графическое владение](../native-render-ownership.md) · [Наблюдение авторов](../scene/native-scene-capture.md).

<a id="что-срезало-пол-и-где-его-переносить"></a>
## Пол: камера, клип и выпуск пакета

| Граница исходника | Канонический владелец |
| --- | --- |
| `0x15B730–0x15B780` | [`native/at1_scene_lists.hpp`](../../../native/at1_scene_lists.hpp): `field_list(floor)` |
| `0x159FC4–0x15AAA8`, `0x15B7F8–0x15BB08` | `author_fields` / `field_quad`: descriptor и вершины |
| `0x157960–0x157D28`, `0x15884C–0x158B58` | `render_field_polygon`, `clip_field_plane`: world transform, clip, projection и выпуск пакета |
| `0x1300B4`, `0x1DDC88` | [`at1_field_camera.hpp`](../../../upstream/runtime/runtime/include/at1_field_camera.hpp): `load_floor_basis`, до отсечения |
| DDS/CLUT, цвет, exact Z, feedback | [`hwdraw.cpp`](../../../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp) и [`native_texture_cache.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/native_texture_cache.hpp) |

Обычный внутренний полигон, 4:3 и широкая геометрия используют один алгоритм. `Patch::scene_clip_aperture` выбирает исходные либо подтверждённые расширенные плоскости. Если доказательства камеры/материала нет, сохраняются исходные границы; это не второй rasterizer. Clip оставляет исходными W, near plane, перспективное ST, epsilon и раздельное округление. Реальные ёмкости position/ST и резерва пакета, наблюдаемые гостевые записи и EE budget сохраняются. Продолжение может вернуться на ребро, плоскость, projection vertex или packet vertex, без повторного исполнения завершённого материала.

Штатный `scissor` и исходный автор TEX0/CLUT определяют допустимость. Нативный raster preflight выполняется до сброса pending IMAGE и изменения ordered state. Недопущенная замена не теряет штатный kick. Формат и порядок `TEX0`, STQ, RGBA, XYZ, scratch-bank и необходимые callbacks всё ещё составляют исходный ABI.

[`instrument_widescreen_units.py`](../../../tools/instrument_widescreen_units.py) закрепляет подлинный ELF, исходные тела и точки возобновления. Камера пола и glyph writer делят `unit_000C`: [`instrument_ui_text_units.py`](../../../tools/instrument_ui_text_units.py) восстанавливает для проверки только точную известную подстановку камеры, проверяет полный хеш предшественника и компилирует преобразованный исходник, не проверочную копию. Лишний, удалённый или изменённый шов не принимается.

<a id="панорама-d007-и-люк-после-боя"></a>
## Qmap: материал, боковая геометрия и продолжение

[`at1_qmap_atlas.hpp`](../../../upstream/runtime/runtime/include/at1_qmap_atlas.hpp) и [`at1_scene_lists.hpp`](../../../native/at1_scene_lists.hpp) владеют локальными вершинами, матрицами и штатными quad/sprite авторами. Три неизменившиеся колонки billboard переиспользуются по точным значениям проекции, базиса и эпохи; колонка положения, гостевые записи и VU status остаются авторскими. Qmap-атрибуция идёт по принятым байтам из RAM/SPR через [`at1_atlas_dma.hpp`](../../../upstream/runtime/runtime/include/at1_atlas_dma.hpp) и [`gif.cpp`](../../../upstream/runtime/runtime/src/gs/gif.cpp) к реальному GS kick. Совпадение адреса, соседней текстуры или номера кадра не подтверждает материал.

`field_side::capture` переносит доказанные боковые записи с фактическим материалом. Для исходной индексированной ячейки сохраняются UV phase, зеркальность, фильтр, палитра и exact depth. При `QWC=0` конечный flush всё ещё публикует подтверждённые записи; физический курсор и размер резерва не обязаны совпадать. Материал, потребовавший продолжения, проверяется в своей очереди. Не подставляйте соседний CLUT и не выбрасывайте потенциально видимый wide fan только потому, что его исходная 4:3 ветка пуста.

Это нативные авторы до проекции и сохранённая привязка исходных draws. Они не дают полного списка всех слоёв мира до cull и не удостоверяют матрицу для промежуточного picking. [Граница вывода поз](../presentation/presentation-timing.md#ordered-model-motion-admission).

Для camera-backed Qmap [`at1_scene_camera.hpp`](../../../upstream/runtime/runtime/include/at1_scene_camera.hpp) различает перспективную проекцию (`W = Z` камеры) и аффинную проекцию исходного автора `0x198DA0` (`W = 1024`). В обоих случаях объём движения покрывает весь интервал, а scissor, допустимая глубина и точные вершины исходников остаются ограничителями. Незнакомая проекция или меняющийся Z на материале без sloped-depth оставляют исходную позу; диагностические причины `qmap-unsafe-sweep` и `qmap-depth-raster` различаются.

У подтверждённых полных Qmap quad локальные углы и UV живут в одном GPU-буфере
для исходного рендера и промежуточных поз. Положение камеры и размер viewport
не входят в идентичность геометрии. Автор передаёт готовую матрицу размещения,
чтобы renderer не повторял проекцию VU перед своим draw. При этом
упорядоченный транспорт ещё сохраняет DMA/GIF для привязки `TEX0`/CLUT,
точного FIFO и совместимых читателей памяти; исходные projected XY нужны
для планирования пересечений и текущего `NativeMotionReplay`. Это не владелец
целой локации: пол, прочие спрайты, модели и HSE используют прежние границы.

## Как проверить

- Source и AOT: [`test_field_camera_source.py`](../../../tests/test_field_camera_source.py), [`test_qmap_corner_source.py`](../../../tests/test_qmap_corner_source.py), [`test_instrumentation_composition.py`](../../../tests/test_instrumentation_composition.py) с оригинальным ELF. Сравнивайте гостевые записи, state VU, budget и continuation отдельно от результата draw.
- Transport: [`test_qmap_atlas_transport.py`](../../../tests/test_qmap_atlas_transport.py), [`test_qmap_field_scratch_capture.py`](../../../tests/test_qmap_field_scratch_capture.py). Проверяйте обе половины SPR, RAM, позднюю перезапись и native refusal.
- Vulkan: [`run_native_geometry_wgpu.py`](../../../tests/run_native_geometry_wgpu.py), [`run_qmap_apron_wgpu.py`](../../../tests/run_qmap_apron_wgpu.py) при `AT1_LINUX_WGPU_ROOT`. Сравните RGBA и depth с независимым эталоном, а не только число принятых draws.
- Windows PLAYER: повторите прогулку в Виоле, первые бои, панораму D007 и люк после боя на изолированной карте. Для 4:3, 16:10 и 16:9 проверьте центр и края на последовательных кадрах. Wide viewport не доказывает наличие отдельного слоя. Для изменений изображения нужны японский контроль и lossless PNG-кропы 1:1. [Сценарии QA](../../testing/battle-layers-text-loading.md).
