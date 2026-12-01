# Время жизни нативных изображений и поверхностей

Источник публикует именованный ресурс, потребитель удерживает его версию.
Адреса GS не выбирают изображения или framebuffer. Четырёхмегабайтного
графического массива, page epochs, swizzle tables, materialize/export bridge
и второго renderer нет.

## Изображения и палитры

[`native_image_resources.hpp`](../../../upstream/runtime/runtime/src/gs/gpu/native_image_resources.hpp)
владеет неизменяемыми image revisions. Ключ задаётся исходным объектом,
частью и банком. Публикация содержит формат, логические размеры и точный
набор линейных пикселей. Заимствованный CPU-буфер копируется до возврата
публикации; его последующее переиспользование безопасно.

Material binding содержит явные ImageSource и PaletteSource. TEX0,
TEXA и CLAMP сохраняют формат, alpha expansion и выборку исходного
материала. Поля физического размещения не предоставляют право прочитать
другой ресурс. Отсутствующий owner, несовместимый формат или недостаточное
изображение вызывают ошибку до draw.

Полная или частичная публикация палитры создаёт неизменяемый снимок.
Незаписанные entries наследуются из ранее выбранной палитры в исходном
порядке. Форматы T8/T8H/T4/T4HL/T4HH и порядок индексов проходят через
один native binding. Предыдущий draw сохраняет свою палитру после новой
публикации или освобождения исходного объекта.

## Цвет и глубина

[`at1_display_resources.hpp`](../../../native/at1_display_resources.hpp)
создаёт две ColorId и общую DepthId на display lifetime. Повторная
инициализация создаёт новые ID. Размер и формат принадлежат поверхности;
адрес FRAME не подменяет идентичность.

`hwdraw` хранит актуальные и удерживаемые generations. Подписанные на
исходные owners слоты переживают submit, resize и восстановление.
Самочтение цвета получает снимок после предшествующих записей. Поздняя
запись использует copy-on-write, если старый цвет ещё нужен читателю.
Depth owner разделяется только по явной DepthId.

`native_depth_sync.hpp` поддерживает упорядоченные представления integer
Z и hardware depth. Смена размера переносит обе плоскости и цвет через
`native_surface_resample.hpp`. RGB24 обновление пишет только RGB;
альфа и depth сохраняются. Поверхность нельзя впервые использовать
до инициализации её владельцем.

## Очередь и ошибка

Публикации, draw, capture и освобождение сохраняют общий FIFO порядок.
Сообщения очереди удерживают собственные payload/lease и не ссылаются
на переиспользуемый scratchpad. Изменение epoch отзывает новые обращения
к старому owner, но не уничтожает уже принятый GPU-кадр.

Принятый native packet claim передаёт draw одному потребителю.
Отказ после передачи владения является ошибкой; replay исходного пакета
не выполняется. Raw IMAGE и неименованный graphics readback также
отклоняются явно.

## Checkpoint

Версия machine state — 24. Она сохраняет image contents, source keys,
палитру, ColorId/DepthId и значения нативных плоскостей. Восстановление
проверяет размеры, форматы и согласованность общей глубины. Обработчик
не восстанавливает GS placement или графический массив.

Старый machine state не принимается runtime. Это не затрагивает формат
обычных игровых сохранений на карте памяти. Достоверность полного
checkpoint подтверждается native reader; чтение его заголовка в
диагностическом инструменте само по себе её не доказывает.

## Проверки результата

| Граница | Проверка |
|---|---|
| Публикация source-owned изображения | `tests/runtime/test_native_movie_images.py`, source texture suites |
| Полные pixels, palette inheritance и lifetime | `tests/rendering/resources/test_native_resource_runtime.py` |
| Surface feedback, capture, shared depth | `tests/rendering/presentation/run_native_motion_prefix_wgpu.py` |
| Удержанный цвет, resize, снимки Z, blend | `tests/run_scene_texture_seal_wgpu.py` |
| RGB без изменения alpha/Z | `tests/rendering/presentation/test_native_rgb_surface_wgpu.py` |
| Очередь, yield и retirement | `tests/test_scene_transport.py`, `tests/test_native_packet_transport.py` |
| Заголовок состояния и rollback timeline | `tests/runtime/test_native_state_layout.py` |

Проверки сравнивают пиксели, глубину, значения и порядок, а не число
бывших dispatch или внутреннюю раскладку удалённой памяти.
