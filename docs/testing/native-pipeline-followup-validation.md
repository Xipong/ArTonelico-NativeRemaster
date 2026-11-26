# Следующие оптимизации native pipeline

Основа — `main` `8a12279b8a01709fa57bd3af54765e5fc95e2666`, включая
PR #41 и последующие изменения до #52. Проверки этой ветки выполнены
27 ноября 2026 года на Linux: Clang 19.1.7 / GCC 14.2, wgpu-native
29.0.1.1 и Vulkan llvmpipe. Windows PLAYER этой ветки пока не запускался.
Это отдельное продолжение [предыдущей работы](native-render-optimization-validation.md).

## Работающие потребители и удаляемая работа

| Исходные данные | Native-владелец / потребитель | Что перестаёт выполняться |
|---|---|---|
| Actor / pose до GIF, `0x126328` | `hse_geometry::build`, затем `EffectRenderer` / `SceneRenderer` | Повторный exact sin/cos одного actor angle и одинакового соседнего combined part angle. |
| Surface corners и текущая source matrix до GIF | Plain/layered compiler и standalone mode-5 compiler; затем source continuation `0x158758` | Повторная VU-проекция двух уже вычисленных corners при точном совпадении входа. |
| Immutable TIM8 palette и indices | `TextureResourceManager` → `ImageMaterial` → material shader | Полный проход проверки expanded RGBA перед upload. Для дробной opacity также убираются повторное premultiply по пикселям и вторая RGBA-копия. |
| Текущие CPU tile jobs / shape records | Render owner в `gpu::submit` | Последовательная зависимость завершения текущих CPU records от предыдущего submit worker. |

### Exact HSE angles

Кэш живёт только внутри одного `build`: один actor sample и последний
combined part sample. Ключ — исходное целое значение угла, без остатка по
4096: даже эквивалентные геометрические повороты имеют разные округлённые
EE radians. Если combined angle равен actor angle, используется тот же
sample. Axis-only путь остаётся без trig. Ошибка любой поздней части
оставляет весь caller output неизменным.

В fixture со 127 частями число trig calls меняется с 254 на 1 при общем
угле, на 2 при повторяющемся отдельном part angle и на 128 при разных
part angles. Старый и новый build дали одинаковые 3 950 784 байта для
576 размещений по 127 частей. Это измерение работы конкретного CPU
компонента; оно не является замером FPS.

### Surface projection replay

Существующий `ProjectionBatch` теперь принимает surface pairs наряду с
wave strips. Лимит общий — 8192 пары. Каждый surface хранит собственную
матрицу: direct HSE может изменить её между слоями. При исчерпании лимита
native geometry продолжает строиться, а source continuation выполняет
обычную проекцию. Batch публикуется после успешной компиляции всей группы.

Runtime допускает только подтверждённый projected-sprite caller
`0x17b62c`, нужный plain/layered/mode-5 owner, точные stack frames,
continuation / layout, count=2, lane, VF0.w, VF20–23 и raw VF4. Затем
восстанавливаются сохранённые VU outputs и sticky status. Загрузки и
записи, clipping, budget, ветвления, packet state и yield/resume остаются
в исходном продолжении. Несовпадение запускает первоначальный VU-блок.
Rotated count=1 surfaces не используют этот pair replay.

### Palette conversion

`hse_source::expand` по умолчанию сохраняет straight RGBA. Новый явный
режим вычисляет premultiplied RGB для 256 palette entries с прежним
округлением `(channel * alpha + 127) / 255`, затем разворачивает indices.
`ImageMaterial::already_premultiplied` передаёт эти байты без новой
конверсии в существующий premultiplied shader contract.

Обычные RGBA и `straight_alpha128` сохраняют прежний upload. Cache identity,
sampler, generation, opacity, eviction и immutable recording ownership
не меняются. Неверные размеры / encoding отвергаются до изменения output.

Текущие HSE consumers передают opacity `{0,255,255}`. Для них удалён
проход по 65 536 expanded pixels; прежний код и так пропускал RGB math и
не выделял prepared buffer для этих значений. Дополнительная экономия
256 KiB allocation/copy относится к дробной opacity, поддерживаемой API
и проверяемой fixtures. GPU upload остаётся тем же: 256×256 RGBA8.

### CPU preparation перед submit drain

`finish_tiles(true)` и `place_shapes()` выполняются до `post::drain()`.
В mode 1 предыдущая job владеет отдельными swapped arena / records /
shapes; в mode 2 CPU payload уже загружен до передачи encoder worker;
mode 0 не имеет предыдущего worker. Admission, cache flush, shared GPU
buffers / groups, native prepare, uploads, encoder и surface operations
остаются после drain.

На Linux helper включён по умолчанию при активном render ring. На Windows
default tile helper выключен, поэтому раннее завершение tile jobs влияет
на явно включённый `PS2_TILE_THREAD`; обычный Windows путь перекрывает
лишь небольшой `place_shapes`. Измеренного выигрыша Windows или driver
latency для этой ветки нет.

## Проверки

| Проверка | Результат / граница |
|---|---|
| `test_effect_recipe.py`, `test_effect_projection.py`, CPU geometry | Clang, включённые assertions и штатные ASan/UBSan: 6 passed; 11 local private ELF/AOT/capture cases skipped. |
| `test_effect_hse_source.py`, `test_effect_hse_geometry.py` | CPU palette / geometry: 2 passed; 2 private asset cases skipped. Palette сравнивается с прежним straight→premultiply для всех 5-bit channel / 8-bit alpha значений. |
| `test_effect_renderer_wgpu.py::test_effect_renderer_warmup` | Реальный WGPU: точные uploaded bytes против прежнего upload, оба samplers, opacity / generation / cache hit, неверный encoding, pixels двух retained recordings. |
| `test_engine_scene_material_wgpu.py`, `test_engine_vertex_reuse.py`, `test_surface_compositor_wgpu.py` | Реальные Vulkan pixels, material/depth и lifetimes: passed. |
| Полный `test_gpu_upload_batch.py` | 28 tests passed, modes 0/1/2. Новый controlled overlap regression проверяет раннее CPU завершение, раздельные данные, GPU boundary guards, полный live-fence credit и ACK 201→202. |
| Submit ASan/UBSan / lifecycle | Overlap, readback и live fence в трёх modes; existing present/device-loss/surface errors и 21 page-cache lifecycle cases passed. |
| Negative controls | Старый main HSE build не проходит новый trig-count assertion; старый submit порядок не проходит overlap regression в modes 1/2. |

ASan и UBSan включены; только LeakSanitizer отключён из-за ptrace среды.
Пропуски не считаются успешной source-проверкой.

CI `native-aot` генерирует raw source из закреплённого `game-data/boot.elf`.
В существующий `test_effect_projected_hse.py` добавлен source span
`0x126328..0x126f18`: 216 actor placements × 12 parts, всего 2592 exact
XYUV quads. Тот же fixture проверяет 200001 sin/cos pairs и projected HSE.
Отсутствие raw inputs в CI является ошибкой. RPK / retained capture
проверки остаются отдельными и не приписываются стандартному CI.

Plain source continuation использует production replay batch во всех
64 mode/variant сочетаниях, включая direct-HSE matrix changes, forced
matrix/local refusal и yield/resume. Mode-5 проверяет standalone sprites
вместе с wave bands. Эти проверки входят в существующий recipe CI gate.

`native-gpu` дополнительно запускает прежние authenticated source / pixel
comparisons для mode-5, waves и plain families. В components добавлены
доступные без retail assets CPU palette и geometry regressions.

## Приёмка и следующие возможности

До готовности к merge требуется штатный Windows PLAYER этой ветки и
сравнение с базой на том же вводе: opening / FMV, эффекты plain/layered и
mode-5, нужное сохранение, resize / menu / reset, картинка, source ACK,
frame-time percentiles и память. Windows qualification предыдущего PR #41
не заменяет проверку этих новых изменений. Поэтому новая ветка остаётся
draft до этой приёмки, как требует `AGENTS.md`.

Следующий конкретный duplicate — direct-HSE float projector `0x128f2c`:
native уже вычисляет его результат, а продолжение пока выполняет исходный
helper. Для него нужен собственный доказанный ABI и state replay.

Полная интерполяция сцены требует живого producer всей упорядоченной сцены,
включая main model raster и его точную depth, identities, camera и разрывы.
Текущий model ingress остаётся private Shadow; `OrderedModelMotion` ещё
не получает полную сцену от игрового пути. PR #39/#40 и перенос plain /
layered из #45 уже находятся в основе и сами этот пробел не закрывают.

Для дальнейшего снятия submit drain нужны отдельные GPU data / params /
cache / uniforms для нескольких jobs и доказанный порядок queue / surface.
Текущий перенос CPU подготовки этого барьера не отменяет. Следующий
дорогой участок следует выбирать по парному профилю обычного PLAYER.
