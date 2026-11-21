# Как проверить разрешение сцены

В QHD различайте **drawable** (например, 2560×1440), **PC scene target** (3200×1800 при 16:9 и 125%) и **GS raster** (при 5× для 640×448 — 3200×2240). Размер одного не доказывает выбор другого, наличие новой детали или успешный present. [Настройки окна](video.md) и [захват drawable](native-present-capture.md).

## От drawable до пикселя

`PS2_WINDOW_WIDTH`/`PS2_WINDOW_HEIGHT` запрашивают окно SDL; `gpu.cpp::attach_surface` получает фактические пиксели. `native_video::scene_extent` применяет процент к **вписанному** viewport без полей. `upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp::scene_picture` проверяет, что *вся* исходная картинка собрана в PC color/depth target. `gpu.cpp::present` выбирает этот результат либо исходную GS-картинку. Отдельно допущенный draw ещё не означает, что кадр дошёл до экрана по PC-пути. Для прямого диагностического запуска есть `PS2_GPU_SCENE_LOG=1` и `PS2_GPU_SCENE_LOG_FRAMES=first,last`; в публичном PLAYER используйте явный `--scene-audit` ниже. `PS2_RENDER_PERCENT` в оконном GPU по умолчанию 100; у headless нет drawable.

- Для sprite-only нужны полный clear, поддержанный не-clear draw и подтверждённая non-movie широкая проекция. Для предыдущего framebuffer нужны сохранившееся владение цветом и разрешение обеих границ источника. Clear-only, неопределённый DAR, известный ролик, alias или несовместимая разметка не становятся широкими от одного размера окна.
- `native_video::raster_plan` при старте выбирает минимальную целую сетку GS, покрывающую цель 640×448 по обеим осям, с ограничениями устройства и 6×. Для QHD 16:9 запросы 50/75/100/125/150/200% дают соответственно 2/3/4/5/6/6×, если поддержаны (200% потребовали бы 8×). На scratch требуется `8 MiB × S²`, на VRAM и её readback — по `4 MiB × S²`, без caches и поверхности. Буферные пределы не гарантируют свободную память. Resize, DPI, смена DAR или Preview меняют viewport и PC target, но не перераскладывают GS VRAM. Для новой сетки нужен холодный старт. Финальный GS resolve интегрирует покрытие при уменьшении до 8:1, unity не фильтруется; при более сильном уменьшении остаётся ограниченный fallback. Это не MSAA и не изменение исходного VFX.

<a id="effect-compatibility"></a>
## Когда эффект остаётся в PC scene

| Случай | Решение и контроль |
|---|---|
| CT24, alpha и depth | Destination alpha равна 128; доступны только представимые blend equations. При DATE нет записи цвета и глубины. `AFAIL=2`: цвет лишь при успешном тесте, глубина — при обоих результатах. PABE с CT24 additive FIX ≤128 разделяет blend/replace по alpha до FBA в порядке примитивов; PABE без ABE не вводит blend. `SCANMSK` проверяет логическую строку GS, не строку финального изображения. Контроли: `tests/test_pc_scene_ct24_blend.py`, `tests/run_pc_scene_afail2_wgpu.py`, `tests/run_pc_scene_pabe_wgpu.py`. |
| Маркер взаимодействия | Source 8000, draws 617/618: `ALPHA=0x8000000044`, vertex alpha 143, bilinear T8/CT16, `TEXA=128`. Снимок предыдущего назначения нужен для `clamp(Cd + (((Cs − Cd) × As) >> 7), 0, 255)`, не для глобального усиления прозрачности. `tests/run_pc_scene_source_over_wgpu.py --work-dir "$AGENT_OUT_DIR" --baseline b9ac22f` сравнивает по слоям, это не FPS. |
| Feedback и дискретная геометрия | Чтение собственной CT24/CT32 scene допустимо при известной позиции и footprint всех point/bilinear taps после предыдущих записей; общий UV transform/неизвестный alias не допускается. Линии и точки занимают только исходные GS cells (ненулевая линия исключает конечную точку). Проверки: `tests/test_pc_scene_feedback.py`, `tests/run_pc_scene_lines_wgpu.py` при 2560×1440 и 2557×1439. |
| Готовая поверхность эффекта | `scene_disjoint_effect` читает CT32, CT24, CT16 или CT16S в CT32/CT24: четыре действительных образца исходной субпиксельной сетки, не sample zero. Дробные FST-края используют полуоткрытые логические ячейки GS и точный PC scissor без сдвига UV. Весь footprint не пересекается ни с color-, ни с depth-записями. Near-unity tent, decoded texture, HD replacement или frozen snapshot остаются на исходном пути. Промежуточную поверхность рисует GS; `[at1-scene-ct16]` считает CT16 draws в завершённой PC-картинке, **не swaps**. |
| Фильтрация материала | Метаданные TEX1 сами по себе не запрещают PC: нужен гарантированный level zero и тот же фильтр (например, fixed LOD K ≤ 0). До восьми bilinear taps по большой оси — для допустимых opaque depth-tested triangles с непересекающейся исходной direct-color текстурой или immutable HD, не point art; не для glyph, indexed stock, feedback и alpha effects. Это не mip selection. `tests/run_pc_scene_anisotropy_wgpu.py --backend vulkan-cpu --baseline b9ac22f` (Linux, `wgpu-py` 0.33.0). |

В старом retail scan при source **25290** исправление дробного покрытия заменило отказ `CT16 effect fractional edge or UV bounds` на deferred QHD PC scene. Это свидетельство *данного* кадра. Допуск форматов проверяется отдельно: production shader (`tests/run_pc_scene_anisotropy_wgpu.py`, `ct16_effect_scale3_mirrored`, `ct16s_effect_scale3`, `ct24_effect_scale2`, `ct32_effect_scale2`) — зеркальные UV и разные упакованные каналы; CPU (`tests/test_pc_scene_feedback.py`, `tests/pc_scene_feedback.inc`) — отказы alias/replacement/frozen batch. По другому скриншоту нельзя установить тот же эффект или финальный маршрут.

<a id="audit-source-routing-over-a-windows-gameplay-window"></a>
## Покадровый аудит в PLAYER

```powershell
Start-Process .\ArTonelico.exe -ArgumentList '--no-hd','--scene-audit','25000,25500' -Wait
python tools/summarize_pc_scene_audit.py user-data/logs/launcher-PID-TICK.log --frames 25000,25500 --require-complete
```

Подставьте фактические `--user-data` и PID/TICK; используйте анализатор из совпадающего SOURCE. Границы положительные, включительные, длина ≤4096 source frames. Диапазон примера — исторический маршрут открытия, не универсальный таймкод. `viewport` — кандидат, **`fitted=WIDTHxHEIGHT+X,Y` — фактически выбранный прямоугольник**, в том числе 4:3 при отказе. Старый лог без `fitted` означает *неизвестно*. `wide_route_interruptions` выявляет GS-серии между соседними широкими PC-источниками, отдельно считает однокадровые; пропуск audit frame не является GS fallback. `wide_source=false` включает 4:3 и неизвестные источники, а не только FMV. В `tools/probe_portable.py` совмещайте `--scene-audit` с точными `--present-frame` в визуальном прогоне; видимость стыка устанавливается по lossless 1:1 crops. Не включайте `--frame-timing` в этот прогон. Проверка анализатора — `tests/test_pc_scene_audit.py`.

**Изолированный контроль плотности:** Windows Vulkan и общий SDK, одинаковые треугольник и QHD drawable при GS 1×/4×/5×, production raster/display/blit, software area oracle ≤1 LSB, mixed axes и unity:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-render-offscreen \
  --keep out/render-percent.json --keep out/legacy-1x.png \
  --keep out/qhd-100.png --keep out/qhd-125.png --keep out/qhd-vs-legacy-diff.png -- \
  /home/xipong/agent-work-main/scripts/agent-python tests/run_render_percent_wgpu.py
```

Исторические сравнения PLAYER (`ae0d970`, `25e4b47`, `ffd23bc`: кадры 8000/8620, 12140/12320, private settings/карта, пары readbacks и пороги) — [точный протокол и результаты на исходной ревизии](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-target-resolution.md). Они не подтверждают текущую производительность, покрытие всех сцен или Keep по одному скриншоту черновика.
