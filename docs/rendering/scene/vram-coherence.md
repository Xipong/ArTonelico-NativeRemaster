# Загрузки GS: какие байты и в каком порядке видит draw

В `upstream/runtime/runtime/src/gs/gpu/gpu.cpp` память и порядок принадлежат WGPU painter. `Identities`, `id_upload`, `stamp_pages` и `id_clut` отвечают за повторное использование, а не за вторую копию игровой VRAM. Полная запись тех же байтов может восстановить прежний content ID; частичная (CT24/8H/4HL/4HH) обязана учесть незатронутые биты. Проверяйте физические адреса после swizzle и wrap 4 MiB, не только экранные прямоугольники.

### IMAGE и CLUT

- `cache_insert` вытесняет только при пересечении интервалов, не вытесняет запись текущего submit; hash hit требует сравнения байтов. До submit у CPU mirror не более двух dirty spans (до и после wrap). `cache_flush_writes()` идёт после `post::drain()`, до capture/encode. При 4 MiB wrap, выходе за page pitch или координаты 2048 сохраняется порядок dispatch. Это не fence на каждую плитку.
- `load_clut()` может повторно использовать **только текущий** raw slot. Должны совпасть CBP/CPSM/CSM/CSA/8-bit/CBW/COU/COV и поколения всех физических страниц источника (`touched <= captured_seq`); pending FRAME/Z writes не должны их затронуть. Read-only depth не считается записью. Для locale-only дополнительно должны совпасть stamps обоих CPU-владельцев палитры после `hd_bind_sources()`. Пользовательский HD не получает это расширение, `--qa-clut-observe` с `--hitch-ms` считает кандидатов без пропуска загрузок. A→B→A не ищет старый slot. Reset/state и пересекающиеся записи отзывают доказательство; сохраняются все 512 значений и валидность зеркал, включая унаследованные entries.
- `batch_conflict()` не сбрасывает открытые draws только из-за чтения CLUT при совпадающих базах: сравнивает адреса загрузки с физическими страницами **покрытой** области FRAME и записываемого Z. При пересечении или wrap остаётся упорядоченный путь. Это позволяет записать CLUT перед открытым batch, не меняя порядок полос и их indexed readers: новый slot не присутствует в уже принятых setup, а лимит 512 не даёт ему обойти кольцо.
- Per-frame DAR передаётся в `present(src, frame, aspect_override)`: `-1` — host preference, `0` — 4:3 по центру, `1` — 16:9. Viewport и blit фиксируются вместе в этой работе; ACK после `wgpuSurfacePresent` относится к точному frame, не к текущей preference. Повторный present не создаёт нового исходного кадра.

### Какая работа остаётся от TEX0 при прямом цвете

`gpu.cpp::cover_direct_clut_loads` работает на уже записанном submit, не на входящем запросе. У одиночной загрузки есть особый случай: её slot видели только текстурированные CT16 setups, а следующая загрузка заменяет **тот же диапазон** entries. Тогда даже разные CBP и изменённые байты источника не делают старую запись наблюдаемой. Следующая загрузка наследует исходный slot предшественника и читает VRAM на прежнем месте. Indexed или неизвестный setup (включая native-only draw), другой диапазон, открытый batch, граница submit или последний slot не допускают пропуска. CPU-учёт CLUT, 512-load budget и индексы чередования нативных passes не сдвигаются. Захват/replay и профилировщик сохраняют полные команды. `[gpu] CLUT: … superseded direct-color dispatches omitted` считает снятые физические dispatch, а не запросы игры.

Свидетель нагрузки: `logs/agent-runs/at-vfx-frame27380-3646843f2ad04af295b02ded5bdd4165/kept/out/vfx-evidence.zip` → `probe-evidence.zip/native.log`, vblank 27380. Из 1903 raster-команд в 1838 записан один sprite с TPSM=2; отдельно 1902 CLUT-команды, CLUT-only replay 5.179 мс. Лог не содержит всех диапазонов CSA; это **не** число устранимых команд текущего PLAYER. На исходном `759a0eee66c0…` в Vulkan-маршруте 71 input: 264116 CLUT dispatch за весь маршрут; EE 27300–27400 — 62/101 интервалов >50 мс, `wait_window` p95 285.42 мс. Отдельные пики EE 26351 и 30584 этой причиной не атрибутированы.

Регрессия: `agent-storage run --task at1-direct-clut -- agent-python -B tests/run_direct_clut_wgpu.py` (обёртки из `/home/xipong/agent-work-main/scripts`). Linux Vulkan исполняет реальный `load_clut → draw → flush_batch → submit`: меняет CBP/CSA, читает промежуточную палитру индексным draw и проверяет полосы с общим базовым адресом. При disjoint pages полосы с read-only depth идут одним raster dispatch; при реальном color alias CLUT видит предыдущую запись. Проверяются 4 МиБ VRAM и 512 raw entries. Тайминг llvmpipe не переносится на Windows/AMD.

### Зеркало CT24 в PC scene

`gpu.cpp::emit_pre()` окружает уведомления **одного disjoint upload dispatch** вызовами `hw::scene_begin_uploads()` / `scene_end_uploads()`. `hwdraw.cpp` собирает каждое поколение framebuffer отдельно. Объединяются только точные прямоугольные покрытия: сначала горизонтальные, затем одинаковые по ширине вертикальные полосы. Отверстия и L-образные обновления не закрашиваются. Canvas mode 2 после канонической загрузки берёт RGB из правильного CT24 VRAM sample при фактическом SCALE, alpha оставляет из native attachment. Одиночный upload вне группы использует исходный packed payload.

Лимиты — 8192 входных прямоугольника на поколение, 32 операции **после объединения** на submit суммарно для current/deferred. 1120 плиток 16×16 в полном 640×448 могут стать одной операцией. Отказ из-за alias/depth, неполной строки, wrap или бюджета инвалидирует затронутую native-копию, не канонический GS upload. Группа не пересекает draw/copy/readback/CLUT; reset/submit сбрасывают накопление.

### Проверка

Команды ниже выполняются из корня проекта внутри `agent-storage run` с `AGENT_OUT_DIR`; для CPU fixtures пути к checkout runtime и SDK можно задать через `AT1_RUNTIME_ROOT` и `AT1_WGPU_ROOT`.

```sh
python -m pytest -q tests/test_vram_coherence.py tests/test_gpu_upload_batch.py tests/test_gpu_present_ack.py
AT1_UI_SANITIZE=1 python -m pytest -q tests/test_vram_coherence.py
AT1_GPU_UPLOAD_SANITIZE=1 CXX=g++ python -m pytest -q tests/test_gpu_upload_batch.py
python -m pytest -q tests/test_pc_scene_ct24_batch.py tests/test_pc_scene_sprite_owner.py
python tests/run_pc_scene_ct24_batch_wgpu.py --work-dir "$AGENT_OUT_DIR/ct24"
```

`vram_coherence_cpu.cpp` сравнивает текущие функции с байтовым оракулом GS по 13 форматам; четыре отрицательных контроля удаляют upload stamp, draw stamp, проверку pending batch и наследование CLUT. Ошибка сборки или падение санитайзера не считается отклонением подмены. `AGENT_OUT_DIR` принимает `vram-coherence.json`, `CXX` выбирает компилятор. CT24 проверяется на обеих базах, SCALE 1/2/3, 640×448 и 1365×767, 4:3/широком кадре, с пустотами и при обоих порядках плиток. CPU проверяет порядок и байты, offscreen — пиксели, но ни один не измеряет FPS игры.

При изменении: один и тот же save/input на изолированных данных, хеши и lossless diff baseline/candidate на 1×, затем на целевом масштабе. Сохраните CLUT, VRAM и границу submit первого отличия. Для исторического VFX-контроля: no-HD FHD, internal 4×, frame 27380, final VRAM `246ef8a310bdeb81`; сравнить raster/CLUT commands и изображение, не считать этот хеш универсальным. Проверка 1902 одинаковых запросов в CPU fixture — не профиль этого кадра.

Происхождение метода: [Grandia III: Open Skies, 0620fd9](https://github.com/GranasSabre/Grandia3-OpenSkies/tree/0620fd911f4966a79f52cf3ac683b678b10e90ff) — заимствован принцип парного сравнения; D3D renderer, карта владельцев и данные не копировались. При переносе кода сохраняйте [полное MIT-уведомление](https://github.com/GranasSabre/Grandia3-OpenSkies/blob/0620fd911f4966a79f52cf3ac683b678b10e90ff/LICENSE). Исторические измерения и patch: [upload/CLUT](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-upload-batching.md), [CT24](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-ct24-mirror-batching.md), [старый patch (не применять к текущему дереву)](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-upload-batching.patch).
