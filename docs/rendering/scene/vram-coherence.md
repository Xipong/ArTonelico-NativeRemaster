# Загрузки GS: какие байты и в каком порядке видит draw

В `upstream/runtime/runtime/src/gs/gpu/gpu.cpp` память и порядок принадлежат WGPU painter. `Identities`, `id_upload`, `stamp_pages` и `id_clut` отвечают за повторное использование, а не за вторую копию игровой VRAM. Полная запись тех же байтов может восстановить прежний content ID; частичная (CT24/8H/4HL/4HH) обязана учесть незатронутые биты. Проверяйте физические адреса после swizzle и wrap 4 MiB, не только экранные прямоугольники.

### IMAGE и CLUT

- Для зависимостей draw/upload диапазоны сравниваются по кольцу физических 4 МиБ VRAM. Текстура с TBP у конца памяти может читать начало; последующий IMAGE туда обязан дождаться её draw. Диапазон длиной не меньше VRAM покрывает всё кольцо. Обычные диапазоны CPU/GPU-арен остаются линейными.
- Учёт происхождения отрисованных данных включает обе крайние страницы непустого полуинтервала, даже если его начало не выровнено на 8192 байта. Для feedback snapshot пересекаются физические части источника и FRAME/записываемого Z; копирование использует физические word offsets и фактический SCALE. Проверки перехода через конец VRAM находятся в `tests/rendering/source_memory/test_gpu_upload_batch.py` и исполняют production queue с контролируемой границей GPU.
- Признак `g_rendered` относится к физическим страницам 8 KiB. База текстуры выровнена лишь на 256 байт: диапазон `[7936,16128)` занимает две страницы, как и диапазон с переходом через конец 4 MiB. `mark_rendered()` и `rendered()` учитывают обе границы, чтобы выборка рисованной текстуры не переходила ошибочно к обычному/static пути. После полного IMAGE признак снимается только у страниц реально загруженных swizzle-блоков; небольшой upload не снимает его с соседнего render target. Координаты IMAGE отдельно оборачиваются по X/Y на 2048. `test_rendered_texture_pages_follow_unaligned_bases_and_vram_wrap` проверяет запись, чтение признака и завершение upload для восьми форматов, шести баз, частичных прямоугольников и wrap, включая сохранение незатронутых страниц. Это CPU-проверка выбора пути, не подтверждение игровых пикселей.
- `cache_insert` вытесняет только при пересечении интервалов, не вытесняет запись текущего submit; hash hit требует сравнения байтов. До submit у CPU mirror не более двух dirty spans (до и после wrap). `cache_flush_writes()` идёт после `post::drain()`, до capture/encode. При 4 MiB wrap, выходе за page pitch или координаты 2048 сохраняется порядок dispatch. Это не fence на каждую плитку.
- Достоверность CPU-копии текстуры проверяется отдельно от возможности объединить dispatch. При X/Y внутри pitch и 2048 один IMAGE с диапазоном не больше 4 МиБ сохраняет точные texel bits даже через физическую границу памяти. Обе копии — HD и боевых материалов — принимают такую загрузку. Диапазон больше VRAM, выход X за pitch или оборачивание координат остаются неоднозначными и снимают достоверность затронутых битов. Порядок GPU-команд через границу VRAM по-прежнему сохраняется.
- Для повторной загрузки в **текущий** slot `load_clut()` проверяет CBP/CPSM/CSM/CSA/8-bit/CBW/COU/COV и поколения физических страниц (`touched <= captured_seq`). Pending FRAME/Z writes не должны их затронуть; read-only depth не считается записью. Для locale-only проверяются также stamps обоих CPU-владельцев после `hd_bind_sources()`. `--qa-clut-observe` с `--hitch-ms` сохраняет физический путь.
- Для CSM1 с 8-битными индексами и CT32-палитрой переход **A→B→A** внутри одного submit может заново привязать уже подготовленный slot A без GPU-загрузки. Проверяются страницы источника, унаследованная верхняя половина, валидность обеих CPU-копий и отсутствие незавершённой записи. Курсор выделения не откатывается вместе с выбранным slot. Если в очереди уже есть непрерывная серия palette-записей, переход на иной slot оставляет физическую запись в серии: иначе последующая частичная загрузка требует отдельного dispatch. Ближайшие проверки — [`test_gpu_upload_batch.py`](../../../tests/rendering/source_memory/test_gpu_upload_batch.py) для порядка и отказов, [`test_native_source_memory_runtime.py`](../../../tests/rendering/source_memory/test_native_source_memory_runtime.py) для readback VRAM и частичной CLUT при обороте слотов.
- `batch_conflict()` не сбрасывает открытые draws только из-за чтения CLUT при совпадающих базах: сравнивает адреса загрузки с физическими страницами **покрытой** области FRAME и записываемого Z. При пересечении или wrap остаётся упорядоченный путь. Это позволяет записать CLUT перед открытым batch, не меняя порядок полос и их indexed readers: новый slot не присутствует в уже принятых setup, а лимит 512 не даёт ему обойти кольцо.
- Per-frame DAR передаётся в `present(src, frame, aspect_override)`: `-1` — host preference, `0` — 4:3 по центру, `1` — 16:9. Viewport и blit фиксируются вместе в этой работе; ACK после `wgpuSurfacePresent` относится к точному frame, не к текущей preference. Повторный present не создаёт нового исходного кадра.

### Повторное использование страниц текстуры

Кэш `texture_id` проверяет точные поля base/pitch/format/extent перед
использованием списка физических страниц. При изменении содержимого с той же
геометрией identity пересчитывается по всем swizzle-блокам, включая повторы
из-за alias или wrap, но заново список страниц не сортируется. Другая
геометрия перестраивает список даже при совпавшем хеше. Новый цвет палитры
по-прежнему может потребовать нового декодирования без изменения texel ID.

### Какая работа остаётся от TEX0 при прямом цвете

`gpu.cpp::cover_direct_clut_loads` работает на уже записанном submit, не на входящем запросе. У одиночной загрузки есть особый случай: её slot видели только текстурированные CT16 setups, а следующая загрузка заменяет **тот же диапазон** entries. Тогда даже разные CBP и изменённые байты источника не делают старую запись наблюдаемой. Следующая загрузка наследует исходный slot предшественника и читает VRAM на прежнем месте. Indexed или неизвестный setup (включая native-only draw), другой диапазон, открытый batch, граница submit или последний slot не допускают пропуска. CPU-учёт CLUT, 512-load budget и индексы чередования нативных passes не сдвигаются. Захват/replay и профилировщик сохраняют полные команды. `[gpu] CLUT: … superseded direct-color dispatches omitted` считает снятые физические dispatch, а не запросы игры.


В [`test_gpu_upload_batch.py`](../../../tests/rendering/source_memory/test_gpu_upload_batch.py) проверяйте зависимые загрузки, alias и порядок вокруг draw. Старый A/B счётчиков `kRaster` зависел от удалённого compute raster; результатов текущей отрисовки из него получить нельзя.

### Запись CT24 в PC scene

`gpu.cpp::emit_pre()` окружает уведомления одного disjoint upload dispatch вызовами `hw::scene_begin_uploads()` / `scene_end_uploads()`. `scene_writer` передаёт точные swizzled footprints через `scene_import_transfer`; затронуты только действительно записанные lanes. Даже если соседние CT24 tiles принадлежат одной картинке, отверстия и другие компоненты нельзя считать записанными. Доказательство переноса действует на данной границе, не сквозь следующий draw/copy/readback/CLUT. Проверка физической адресации и упорядоченного импорта — `tests/rendering/source_memory/test_native_source_memory_runtime.py`.

### Полная очистка packed-банка без GS raster

Исходный EE-автор `0x17b1dc` вызывает `0x33d8c8` в `0x17b31c` для очистки scratch перед волной. [Допуск CT16](native-scanout-census.md#ct16-наблюдавшийся-producer-не-допуск-по-номеру-кадра) определяется по действительным writer, reader и поколениям; номер кадра и форма очистки не удостоверяют SCANMSK, полный footprint или границу batch. Растровые команды потребляет WGPU renderer, а точные packed lanes экспортируются на границах нужных readers. Историческая оптимизация прямого packed bank clear с `kRaster` не является текущим путём; проверяйте оба halfword, CT24 high byte и read-after-write через живой [путь памяти](../native-render-ownership.md#colordepth-feedback-и-потребители-памяти).

### Проверка

Команды ниже выполняются из корня проекта внутри `agent-storage run` с `AGENT_OUT_DIR`; для CPU fixtures пути к checkout runtime и SDK можно задать через `AT1_RUNTIME_ROOT` и `AT1_WGPU_ROOT`.

```sh
python -m pytest -q tests/rendering/source_memory/test_vram_coherence.py tests/rendering/source_memory/test_gpu_upload_batch.py tests/rendering/source_memory/test_gpu_pipeline_upload_coverage.py tests/rendering/presentation/test_gpu_present_ack.py
AT1_UI_SANITIZE=1 python -m pytest -q tests/rendering/source_memory/test_vram_coherence.py
AT1_GPU_UPLOAD_SANITIZE=1 CXX=g++ python -m pytest -q tests/rendering/source_memory/test_gpu_upload_batch.py
python -m pytest -q tests/rendering/source_memory/test_pc_scene_ct24_batch.py tests/test_pc_scene_sprite_owner.py
python -m pytest -q tests/rendering/source_memory/test_native_source_memory_runtime.py
```

`vram_coherence_cpu.cpp` сравнивает текущие функции с байтовым оракулом GS по 13 форматам; четыре отрицательных контроля удаляют upload stamp, draw stamp, проверку pending batch и наследование CLUT. Ошибка сборки или падение санитайзера не считается отклонением подмены. `AGENT_OUT_DIR` принимает `vram-coherence.json`, `CXX` выбирает компилятор. CPU-проверка CT24 покрывает пустоты и целые страницы, а `test_native_source_memory_runtime.py` с `AT1_LINUX_WGPU_ROOT` сверяет текущий `source_memory.wgsl` и реальные readback. Прежние отдельные сравнения растеризации на GS 2×/3× не являются частью этой проверки.

При изменении: один и тот же save/input на изолированных данных, хеши и lossless diff baseline/candidate на 1×, затем на целевом масштабе. Сохраните CLUT, VRAM и границу submit первого отличия. Проверка одинаковых запросов в CPU fixture не измеряет игровой кадр.

Происхождение метода: [Grandia III: Open Skies, 0620fd9](https://github.com/GranasSabre/Grandia3-OpenSkies/tree/0620fd911f4966a79f52cf3ac683b678b10e90ff) — заимствован принцип парного сравнения; D3D renderer, карта владельцев и данные не копировались. При переносе кода сохраняйте [полное MIT-уведомление](https://github.com/GranasSabre/Grandia3-OpenSkies/blob/0620fd911f4966a79f52cf3ac683b678b10e90ff/LICENSE).
