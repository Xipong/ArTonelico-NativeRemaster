# Пол, Qmap и боковая геометрия

[Карта проекта](../../PROJECT_MAP.md) · [Владение графикой](../native-render-ownership.md).

<a id="что-срезало-пол-и-где-его-переносить"></a>
## Пол: исходные вершины и GPU-проекция

| Граница исходника | Владелец |
| --- | --- |
| `0x15B730–0x15B780` | `at1_scene_lists.hpp::field_list`: обход и видимость исходных объектов |
| `0x159FC4–0x15AAA8`, `0x15B7F8–0x15BB08` | Descriptor, локальные вершины, материал и постоянный `WorldGeometry` |
| `0x157960–0x157D28`, `0x15884C–0x158B58` | Прямая публикация мировой геометрии; прежние CPU clip/project/packet loops удалены |
| `0x1300B4`, `0x1DDC88` | `at1_field_camera.hpp`: исходные P/V и отдельные игровые матрицы |
| Raster и sampling | `hwdraw.wgsl`, `hwdraw.cpp`, `native_texture_cache.hpp` |

Пол сохраняет локальные вершины у постоянного ресурса. Если нативный рендерер не может подтвердить, что полигон целиком внутри исходных плоскостей, он один раз отсекает его для текущих модели и плоскостей и публикует оставшиеся углы вместе с STQ. Неизменившийся набор использует тот же буфер. Шейдер проецирует углы, проверяет ближнюю плоскость и формирует STQ и integer depth для растеризации. Исходная геометрия остаётся доступна промежуточной камере и широкому полю зрения.

Материал и порядок исходных callbacks сохраняются. Yield не повторяет завершённый callback и не возвращает управление удалённому writer. Именованные параметры `WorldMaterial` сохраняют материал; атрибуты каждой вершины принадлежат её draw.

<a id="панорама-d007-и-люк-после-боя"></a>
## Qmap, panorama и billboard

Пять исходных Qmap writer families публикуют локальные вершины непосредственно через `at1_qmap_atlas.hpp`. Типы 50 и 51, пол, decor, backdrop и billboard используют постоянные resource leases. Геометрия больше не зависит от атрибуции PACKED или GS kick.

`WorldResources` проверяет реальные записи исходной памяти и освобождение блока. Неизменённая сетка сохраняется между исходными и промежуточными кадрами. UV phase, зеркальность, фильтр, палитра, STQ и глубина принадлежат ресурсу/материалу; положение billboard и камера принадлежат экземпляру.

`at1_scene_camera.hpp` различает перспективную камеру (`W = Z`) и исходную affine-камеру `0x198DA0` (`W = 1024`). Панорама сохраняет свой исходный расчёт отражения и проекции. `OrderedSceneFrame` удерживает геометрию, material/image leases и порядок слоёв; выборка между исходниками изменяет только камеру и динамическое состояние.

В 16:9 и 16:10 ширина нативной апертуры меняется без повторного преобразования исходной геометрии. Полный scissor расширяется, частичный сохраняет исходный смысл. Игровой picking использует исходные игровые матрицы.

## Проверка

- Source/AOT: [`test_field_camera_source.py`](../../../tests/rendering/geometry/test_field_camera_source.py), [`test_qmap_atlas_transport.py`](../../../tests/rendering/geometry/test_qmap_atlas_transport.py) и [`test_instrumentation_composition.py`](../../../tests/test_instrumentation_composition.py) с оригинальным ELF и raw AOT. Проверяются локальные координаты, материалы, callbacks, budget и continuation.
- Ресурсы: [`test_native_geometry_contract.py`](../../../tests/rendering/geometry/test_native_geometry_contract.py) проверяет lifetime и wire-границу. Реальный [`run_scene_texture_seal_wgpu.py`](../../../tests/run_scene_texture_seal_wgpu.py) сравнивает удержанные color/depth после изменения источника; [`run_native_afail_wgpu.py`](../../../tests/run_native_afail_wgpu.py) сверяет RGBA, packed Z и float depth с независимым эталоном.
- WGPU: [`tests/run_qmap_apron_wgpu.py --world-motion-only`](../../../tests/run_qmap_apron_wgpu.py) сравнивает RGBA и depth для Qmap, STQ fan, panorama, affine camera, resident DDS, HiP, point/line и широких апертур, включая повторную выборку и изменение камеры.
- Отсечение пола. [`run_native_motion_prefix_wgpu.py world-floor-clip`](../../../tests/rendering/presentation/run_native_motion_prefix_wgpu.py) сверяет RGBA и обе глубины с независимо подготовленными полигонами, включая текстурированный пол при интерполяции наклонной плоскости и полностью отсечённую позу.
- Обычный PLAYER: прогулка, бои, панорама и переходы с lossless сравнением исходных и промежуточных кадров. Компонентные проверки не устанавливают темп всей кампании.
