# Native loading hitch: upload-cache ring / batching

## Причина и изменение

Owner: `runtime/src/gs/gpu/gpu.cpp`: `cache_insert()` → `queue_upload()` → `submit()`.
GIF уже передаёт IMAGE блоками (`gif.cpp::walk` → `gs::write_image` → GPU); обход GIF не изменён.

В старом кольцевом allocator условие `front.offset < head + words` считало старейшую запись пересекающей новую даже тогда, когда вся запись лежала **позади** head. Защита `front.used == g_serial` отказывала во вставке; `queue_upload()` воспринимал это как настоящее заполнение кольца и выполнял `emit_all(); submit();` почти на каждую повторную малую IMAGE-загрузку. Кольцо фактически сохраняло одну запись.

В исходном измерении `logs/agent-runs/at-native-paced-hitches-ab01cef186de4dc499d2d0d531c886b6/kept/out/probe-evidence.zip`, `native.log`, видны кадры с **1120 submits / 1120 upload-команд**, примерно 1.01 MB arena и очень малым draw load; GIF занимает порядка 180 ms. CPU fixture до исправления воспроизвёл тот же счётчик без GPU/игры.

Исправление:

- Вытеснение только при настоящем пересечении интервалов старой записи и новой аллокации. Current-submit pin, byte-exact cache lookup, hash collisions и fallback при настоящем заполнении сохранены.
- Смежные вставки объединены в dirty spans существующего CPU mirror. Не более двух интервалов до submit: до конца кольца и после одного wrap; второй успешный wrap запрещают current-submit pins. Дополнительной копии payload/новой безразмерной очереди нет.
- `cache_flush_writes()` выполняется в `submit()` **после `post::drain()` и до profile/capture/encode**. Предыдущая GPU-работа остаётся раньше записей cache в порядке WebGPU queue; новая — после них. Все readback/state/display пути используют этот же submit.
- Большее реальное группирование потребовало консервативной защиты физических alias: при 4 MiB wrap, выходе x за page pitch либо координат за 2048 нельзя считать непересекающиеся прямоугольники независимыми. Такие IMAGE chunks сохраняют отдельные упорядоченные dispatch, даже при одинаковом image id; pending batch также заканчивается до опасного pre-op. Это не добавляет submit/GPU wait на каждую такую запись.

Шейдеры, пиксельная математика, число команд/кадров, mipmaps, quality, backend selection, startup diagnostics и presentation ACK не урезаны.

## Per-frame DAR handoff

Private API:

```cpp
bool present(const DisplaySource &src,
             std::uint64_t frame = 0,
             int aspect_override = -1);
```

`-1`: существующий `g_options.widescreen`; `0`: centered 4:3; `1`: 16:9.
`present()` фиксирует fit в blit words текущего кадра. `submit()` строит viewport из этих же фиксированных размеров, а не из нового чтения host preference. Async job сохраняет собственные blit words и уже закодированный viewport вместе с encoder/texture/frame token. Записи в `g_options` нет. Старый bool «handled by GPU» и ACK точного uint64 frame после `wgpuSurfacePresent` сохранены. `present_again()` не изменён.

## CPU evidence

Новые исходники: `tests/test_gpu_upload_batch.py`, `tests/gpu_upload_batch_cpu.cpp`.
Fixture включает **реальные неизменённые функции** GPU upload/cache/pre-op/submit/download/present и software GS addressing/pixel helpers. Только WebGPU C API исполняется на CPU; optional hardware renderer/tile worker запрещены. Это проверка транспорта/порядка, не исполнение WGSL на GPU.

| Повторная загрузка 1120 × 1024 bytes | До | После |
|---|---:|---:|
| submit | 1120 | 1 |
| upload dispatch | 1120 | 1 |
| cache WriteBuffer | 1120 | 1 |
| сохранено cache entries | 1 | 1120 |

Первый проход (ещё не cached): 1 dispatch / 1 submit / 0 cache writes. Третий проход (cache hit): 1 / 1 / 0. На всех проходах полный VRAM совпадает с последовательным software oracle. Записано ровно 1,151,360 cache bytes при создании записей, включая исходный padding; повторного payload upload на hit нет.

Пять unittest методов PASS на Clang и GCC + ASan/UBSan:

- bulk, ordering/readback и DAR выполняются с submit-thread modes `0`, `1`, `2`;
- variable-size ring allocation, настоящий pin отказ, освобождение после submit, wrap, два точных dirty spans, hash collision / memcmp, oversize refusal;
- aliased 32/24/4-bit uploads, alpha-preserving writes, partial-byte IMAGE, CLUT видит прежнюю версию до перезаписи, local copy и download-barrier; весь VRAM byte-exact;
- физические alias не объединяются в один unordered dispatch (4 MiB / pitch / coordinate wrap);
- DAR `-1/0/1` при обоих host preferences, integer centering, совпадение viewport/blit и точного frame ACK после изменения preference уже после handoff.

Существующие `test_gpu_present_ack.py`: 2 метода PASS, sync и оба async modes, включая негативный mutant с потерянным queued frame token. Startup/shader pixel acceptance переиспользуется: соответствующие shader/startup/ACK implementation bytes не менялись, кроме совместимого дополнительного DAR аргумента и sealed viewport.

Команды из корня проекта:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-upload-final -- /home/xipong/agent-work-main/scripts/agent-python -m unittest tests/test_gpu_upload_batch.py -v
/home/xipong/agent-work-main/scripts/agent-storage run --task at-upload-san -- env CXX=g++ AT1_GPU_UPLOAD_SANITIZE=1 /home/xipong/agent-work-main/scripts/agent-python -m unittest tests/test_gpu_upload_batch.py -v
/home/xipong/agent-work-main/scripts/agent-storage run --task at-upload-ack -- /home/xipong/agent-work-main/scripts/agent-python -m unittest tests/test_gpu_present_ack.py -v
```

Workspace-relative receipts under `logs/agent-runs/` (each retains stdout/stderr tails):

- RED allocator: `at-upload-red-902b3a41620d4933bad42df06f3165ef/receipt.json`.
- RED physical-alias grouping: `at-upload-alias-red-8847991db2504b609c832a88215dad94/receipt.json`.
- Clang GREEN: `at-upload-final-99ce77d653dc4b68ab7b0c2b6aa7e175/receipt.json`.
- GCC ASan/UBSan GREEN: `at-upload-san-bf182e5aa3c846efa99e99cc6e5624e5/receipt.json`.
- ACK GREEN: `at-upload-ack-8f5946acfac7419e8f86519a50668ace/receipt.json`.

Exact incremental owner patch (against inherited startup/ACK source): [native-upload-batching.patch](native-upload-batching.patch).

Source SHA-256 at handoff:

```text
0a550ab6e358a136df4bcac5242595f2a5a7b80bc8d8d34e802490bb5fc1c8e2  runtime/src/gs/gpu/gpu.cpp
b10391b2921818e8f313bb28fd6329902b239cd0caec2d6e999a02214fc0cf3a  runtime/src/gs/gpu/gpu.hpp
3b1239e8c850d937ca86ec0b4a7191338c40fa4ee6a9703b0807a204f5e7ed33  tests/gpu_upload_batch_cpu.cpp
1f78e9ff750405d68a55cf75b21a8409ef0bdcf2728d92b9aedf1f3f11486074  tests/test_gpu_upload_batch.py
```

## Реальная интеграционная проверка

Desktop-v3: native Vulkan4×, client1920×1080, штатный ограничитель,1200 EE refreshes. В `at-desktop-v3-paced-3121a2a081bb411d8b581a857963cfab/kept/out/probe-receipt.json` записано1199 интервалов за20.1602s:59.474 refresh/s, median16.83ms, p95=16.83ms, max27.86ms. До batching в сопоставимом paced сценарии:51.272 refresh/s, p95=21.042ms,max189.1ms. Это измерение refresh clock **после первого кадра**, а не уникальных изображений, задержки ввода или холодного старта.

Pre-frame работа остаётся: в этом запуске Vulkan скомпилировал9 shaders за2361ms, весь probe с запуском/снимком занял26.378s. Настоящие GPU captures FMV4200, scene14400 и первого battle30000 кадров прошли; normal/wide FMV-пара pixel-identical. Сохранение render quality не выводится только из CPU fixture. Аудио и вся игра этим набором не сертифицированы.

Старое условие cache ring и dirty spans проверены напрямую; сравнение paced wall-clock подтверждает исчезновение наблюдавшихся~180ms ранних задержек, но не утверждает отсутствие любого hitch на протяжении всей игры.

## Ограниченное переиспользование текущего CLUT (VFX)

В `gpu.cpp::load_clut()` добавлен один bounded certificate **только текущего raw slot**, не новый palette cache. Повторный запрос не создаёт новый slot/pre-op и не разрывает batch, только если:

- совпадают все восемь source-полей существующего load record (`CBP/CPSM/CSM/CSA/8-bit/CBW/COU/COV`) и destination последней эффективной загрузки остаётся текущим slot;
- все физические страницы источника имеют `g_id.touched[page] <= captured_seq`. Страницы перечисляются существующими `fmt_words`/`for_cells` ровно для областей `id_clut`/WGSL `clut_read`, включая дальние страницы CSM2 и wrap 4 MiB. Хеши palette/block identity не используются как доказательство равенства;
- pending batch не может писать ни в одну из этих физических страниц (frame/depth; с учётом unaligned base и wrap). Pending draw ещё не stamped: это отдельная необходимая проверка **до** обхода `queue_pre()`.

Сертификат снимается с прежнего пути только при включённом существующем generation owner (`g_dec_on`), обычном compute painter, CPSM32/16/16S, без HD/live-HW/HW-cache. Остальные режимы оставлены без изменения. Любая другая эффективная CLUT load заменяет единственный сертификат; A→B→A не ищет старые palettes. Reset/state invalidates через прежний `everything_fresh()`; source upload/partial-byte/alias, local copy и flushed draw — через прежние `id_upload()`/`stamp_pages()`. Исторические slots не перезаписываются при reuse, обычный slot ring/submit guard для реальных загрузок сохранён.

CPU fakeCAPI: прежний owner дал RED на новых 1902 одинаковых source-valid запросах с отдельным `emit_pre()`; после изменения **1902 → 1 реально исполненный CLUT dispatch**. Это синтетический operation-count observer, не утверждение о 1902 запросах реального VFX-кадра. Один regression case проверяет все 512 raw entries и наследуемые хвосты, CSM1/2, 4/8-bit, CPSM16/16S/32, изменение дальнего CSM2 source page при wrap, deferred partial24 IMAGE alias, local copy, reset, исторический slot, pending raster→CLUT порядок и ring wrap после 2051 различных effective loads. Raster здесь — recording palette consumer, **не** исполнение WGSL/pixel acceptance.

Affected module: `tests.test_gpu_upload_batch` — 6 методов PASS (Clang, один CPU compiler run; существующие mode 0/1/2 observers сохранены). После добавления дальнего-page witness повторён только новый case: PASS, 7698 assertions. Команды:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-clut-native -- /home/xipong/agent-work-main/scripts/agent-python -m unittest tests.test_gpu_upload_batch -v
/home/xipong/agent-work-main/scripts/agent-storage run --task at-clut-pages -- /home/xipong/agent-work-main/scripts/agent-python -m unittest tests.test_gpu_upload_batch.GPUUploadBatchCPU.test_clut_current_slot_reuse_raw_bytes_order_and_invalidation -v
```

Остаётся parent acceptance: один combined successor build и тот же no-HD FHD/internal4× frame27380 replay. Сопоставить число CLUT/raster commands, final VRAM hash `246ef8a310bdeb81` и реальные изображения; FPS/латентность из CPU fixture не выводятся. Счётчик `[gpu] CLUT: <requests> requests, <reuses> current-slot reuses` ограничен двумя uint64 totals и выводится только существующим `stats()`; он покажет actual safe-hit count без request-by-request лога. Если safe-hit count мал/нулевой, более широкая дедупликация этим не обоснована. Уже измеренный другой hotspot — 1903 raster dispatch / 14.381 ms raster-only, при main raster 1.471 ms; command overhead остаётся отдельным кандидатом, не доказанной причиной window-wait hitch.
