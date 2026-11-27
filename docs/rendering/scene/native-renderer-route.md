# Нативный рендерер: где менять выборку

PLAYER использует один встроенный WGPU-рендерер. В `upstream/runtime/runtime/src/gs/gpu/` `gpu.cpp` сохраняет порядок исходных данных и передаёт draw в `hwdraw.cpp` / `hwdraw.wgsl`; `source_memory.wgsl` только обслуживает переносы, палитру, нативный canvas и импорт готового изображения на показ. Дробный масштаб и широкое окно не меняют темп игры и не отключают эффекты. См. [графическое владение](../native-render-ownership.md), [старт устройства](shader-startup.md) и [когерентность памяти](vram-coherence.md).

## Из каких байтов получается ключ HD

[Канонический `replacement_stream.hpp`](../../../native/at1_hd_replacement_stream.hpp) и его runtime-зеркало следуют [PCSX2 `GSTextureCache.cpp`](https://github.com/PCSX2/pcsx2/blob/8d08f5337c87f187115e9d39391637d0761d6166/pcsx2/GS/Renderers/HW/GSTextureCache.cpp) (`HashTextureLevel`, `Create`) и [`SourceRegion::Create`](https://github.com/PCSX2/pcsx2/blob/8d08f5337c87f187115e9d39391637d0761d6166/pcsx2/GS/Renderers/HW/GSTextureCache.h). Вход — согласованное логическое состояние VRAM именно для этого draw, TBP/TBW/PSM и CLUT slot; не последние IMAGE bytes, не устаревшая CPU `memory()` и не readback на каждый draw.

- Origin и extent вычисляются по **текущему** TEX0/CLAMP, не по имени файла `-r…`. Нулевая extent означает полную ось. Для PSMT8/4 нормального размера хешируйте сырые блоки по 256 байт в координатном порядке; для малых, masked (8H/4HL/4HH) и region — полезные строки однобайтовых индексов. Y-only от нуля может остаться на raw-block пути, X-region — нет. TW/TH > 10 отвергаются.
- У CT32 полный блок тоже сырой; на узкой/region ветке `rect.left - block_rect.left` — сдвиг **в байтах**, не в пикселях ×4. CT24/16/depth не являются заменой CT32. Для indexed CLUT передайте активные 16/256 развёрнутых entries в порядке индексов, little-endian с исходной alpha (CPSM/CSA/CSM/TEXA именно этого slot).
- Каждый применимый игровой mip со своим TBP/TBW/region дописывается в **тот же** XXH3 state. Нет mip в DDS ≠ нет mip в ключе. `texture_id`/`palette_id` отслеживают изменения, не заменяют digest. Lookup по полному ключу, чтение DDS и реальный replacement draw — три разных события. Сэмплируйте дробные HD-координаты до округления, не прогоняйте готовый RGBA через CLUT. Если замена не найдена, нативный материал использует декодированный исходник.

## Nearest по ранее отрисованному источнику

Проверяйте производителя исходной текстуры и версию native color/depth attachments, которую импортёр видит на границе чтения. Отдельно сверяйте фазу UV, CLAMP и выбор nearest/bilinear в материале. Старые тесты `exact_candidate` и tilebin из истории относятся к удалённому вычислительному raster path, а не к текущей геометрии.

## FMV: что действительно установлено

Для видимого шва сравните одинаковую фазу и кроп на 1× и повышенном масштабе, отдельно — пиксели до GS и после выборки. Одна решётка на скриншоте не отличает ошибку IPU/VRAM от coverage, границ sprite/UV или фильтра. Учитывайте XYZ/XYOFFSET, UV/STQ, TEX0/TEX1, CLAMP, FRAME и alpha-test. Не лечите отдельный фон глобальным сдвигом. Для воспроизводимого сравнения полос и цельного слоя см. [титульный фон](native-title-backdrop.md).

Для разбора задержки отделите время WGPU (`PS2_GPU_WGPU_TIME=300`), readback (`PS2_READBACK_LOG`) и hitch (`PS2_HITCH_LOG=<ms>`). `PS2_PRESENT_LOG` меняет режим submit thread; для окончательного сравнения оставьте одинаковые окно, поток и capture policy без лишнего лога.

История: [исследование native/внешнего GS и его замеры](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-renderer-route.md); [первый эксперимент nearest](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-render-target-sampling.md). Их конфигурации и результаты не описывают текущий PLAYER.
