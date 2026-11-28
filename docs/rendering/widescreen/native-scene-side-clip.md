# Пол, борт и задник: текущий контракт

<a id="что-срезало-пол-и-где-его-переносить"></a>
## Текущий production-путь

Общий контракт renderer описан в [нативном владении графикой](../native-render-ownership.md). В `at1_scene_lists.hpp` перенесены общий обход field records, все 55 видов descriptor author и построение quad. Для пола теперь также полностью заменены world transform, polygon clip, projection и packet author. Нативный GPU исполняет все поступившие примитивы на своих color/depth attachments.

| Исходный участок | Текущий владелец |
|---|---|
| `0x15B730–0x15B780` | `field_list(floor)`: нативный обход records |
| `0x159FC4–0x15AAA8`, `0x15B7F8–0x15BB08` | `author_fields` / `field_quad`: descriptor и vertex author |
| `0x157960–0x157D28` | `render_field_polygon`: полная геометрия и packet author пола |
| `0x15884C–0x158B58` | `clip_field_plane`: нативный edge clip позиции и ST |
| `0x1300B4`, `0x1DDC88` | [`at1_field_camera.hpp`](../../../upstream/runtime/runtime/include/at1_field_camera.hpp): `load_floor_basis` до отсечения |
| Апертуры пола, моделей, Qmap и actor | Общий `at1_scene_visibility` и source camera proof |
| Draw, material, targets и texture feedback | `hwdraw`, `TextureDecoder` и `native_texture_overlay` |

`try_scene_side_clip`, `SceneClipStage` и ограниченный private replay удалены. Обычный внутренний полигон, 4:3 и широкая геометрия проходят один нативный алгоритм. `Patch::scene_clip_aperture` выбирает плоскости: исходные либо расширенные горизонтальные и, при подтверждённой камере, нижнюю. Отсутствие proof не возвращает управление старому AOT clip. Исходные camera planes не изменяются в RAM; near plane, W и perspective ST сохраняются.

Clip вычисляет каждое ребро с прежними EE/VU операциями, epsilon и раздельным округлением умножения и сложения. Его результат записывается непосредственно в текущую рабочую область. Десять вершин — ёмкость исходных position/ST arrays; выход за неё не запускает второй алгоритм. Guest frames 928 и 176 байт сохраняют позиции циклов, пару рабочих массивов, плоскость, счётчики и material state. Реальный EE budget учитывается во время исполнения; preempt на завершённом ребре, плоскости, projection vertex или packet vertex возобновляет тот же owner. Нет копии CPU, фиксированного лимита replay или повторного клипа при маленьком остатке бюджета.

Texture/CLUT preparation и scratch-bank reservation остаются настоящими ресурсными callbacks с прежними arguments и return PC. Нативный packet author сохраняет порядок TEX0, STQ, RGBA и XYZ и резерв `3+3*N`; результат поступает в единственный native renderer через общий data ABI. Нет старого растеризатора, работающего параллельно с этим renderer.

Нативный raster preflight проходит до сброса pending IMAGE и изменения
ordered state. При отказе замена не забирает штатный kick.

[`instrument_widescreen_units.py`](../../../tools/instrument_widescreen_units.py)
проверяет полный исходный ELF/AOT, тела и continuation labels. Камера пола
и glyph writer делят `unit_000C`: [`instrument_ui_text_units.py`](../../../tools/instrument_ui_text_units.py)
восстанавливает только точную известную подстановку камеры для проверки
хеша предшественника; собирается изменённое тело, а не проверочная копия.
Удалённый, изменённый или лишний шов отказывает. Проверяются retail AOT,
низкий budget, yield/resume и исходные результаты 4:3/16:9.

<a id="панорама-d007-и-люк-после-боя"></a>
## Qmap: материал, боковая геометрия и продолжение

`compose_field_basis` переиспользует три колонки billboard только на
точном обычном RAM-пути при совпадении контекста, реальных VU/RAM
операндов и эпохи atlas DMA. Четвёртая колонка позиции вычисляется заново;
записи в гостевую память, EE budget и sticky flags VU сохраняются.
Watch, невыравненный путь, несовпадающий потребитель или операнды
не получают права на reuse. Это не кэш по адресу объекта.

Qmap type-50/51 side owner — `field_side::capture` в
`upstream/runtime/runtime/include/at1_qmap_atlas.hpp`. Это не полный
world-space provider. Общий `at1_scene_visibility.hpp` проверяет исходную
камеру; side transport не должен изменять исходное 4:3, координаты UV,
перспективу, Z или порядок. Type-50 передаёт доказанный atlas-cell
вместе с принадлежащим автору DMA и GIF tag/kicks. Билinear U можно
ограничить только подтверждённой ячейкой; V, UV phase и TEX0/CLUT
side effects сохраняются. RAM и scratchpad используют одно происхождение
ячейки, а не хеш текстуры или имя карты.

При QWC=0 конечный flush всё ещё публикует подтверждённые side records;
reservation QWC и физический cursor не обязаны совпадать. Pending
material требует продолжения с актуальным состоянием на той же границе
владения; запрещены stale TEX0/CLUT и отбрасывание полностью
4:3-clipped, но wide-visible fan только потому, что stock fan пуст.
Неизвестный callback/материал отказывает на границе допуска, не
подменяется фиксированным цветом. Scissor/aperture не растягивает
исходный фон. Живые source callbacks и fixed-layout transport остаются
до переноса их потребителей.

Эти авторы не удостоверяют полный world-space snapshot или промежуточную
матрицу picking. [Допуск смешанной позы](../presentation/presentation-timing.md#ordered-model-motion-admission).

## Как проверить

- `tests/rendering/geometry/test_field_camera_source.py`,
  `tests/rendering/geometry/test_qmap_corner_source.py` и
  `tests/test_instrumentation_composition.py` проверяют точные author sites,
  VU state, guest writes, budget и composition камеры с glyph writer.
- Сопоставить источник `field_list` / `author_fields` /
  `render_field_polygon` / `clip_field_plane` и `field_side::capture` с
  исходными инструкциями, реальными TEX0/CLUT, offsets, bank/cursor/QWC
  и фактически принятой геометрией. `[at1-qmap-apron]` — агрегат,
  не доказательство материала отдельного descriptor.
- `tests/rendering/geometry/test_native_geometry_contract.py`,
  `tests/rendering/geometry/test_native_fog_callbacks.py`,
  `tests/rendering/geometry/test_qmap_atlas_transport.py`, `tests/rendering/geometry/test_qmap_field_scratch_capture.py`
  — source/material/transport. `tests/rendering/geometry/run_native_geometry_wgpu.py` и
  `tests/run_qmap_apron_wgpu.py` —
  полный color/depth offscreen, непрерывность и side-apron.
- На обычном PLAYER повторить переходы в двух первых боях, D007 и люк
  после боя и прогулку в лесу Виолы с тем же вводом, exact-source
  захватами до/во время/после выпадения слоя. Проверить исходный центр,
  оба края и настоящий 4:3 отдельно. Если кадр остался wide, но пол
  обрывается внутри него, это дефект слоя, не весь scanout.

Открытая граница: компонентная проверка и историческое исправление
частного маршрута не заменяют приёмку текущего полного owner.
[Проверка изображения и QA](../../testing/battle-layers-text-loading.md).
