# Исходные изображения и палитры

Менеджер текстур публикует изображения по исходному объекту игры. Нативный
материал удерживает неизменяемые image/palette leases; адрес загрузки в GS,
номер страницы и CLUT slot не входят в ключ нативной текстуры.

## Исходный автор

`at1_texture_manager.hpp` заменяет загрузочные хвосты `0x10ccc4…0x10cd58`
и `0x10ce10…0x10cf14`. Выделение, выбор банка, исходный flush и residency
bookkeeping остаются у менеджера. Его загрузочный хвост передаёт `Upload`
с форматом, размером, meaningful pixel bytes и `SourceIdentity` напрямую.
Он больше не строит BITBLT/TRX/GIF и не вызывает TEXFLUSH или SDK upload.
Возврат после yield продолжает исходную функцию без повторения публикации.

Идентичность состоит из адреса исходного 320-байтного descriptor, части
изображения и выбранного банка палитры. Это адрес объекта игры, а не
видеопамяти. `Retire` на reinitialize, release и reset завершает его lifetime.
Другой объект, загруженный по тому же адресу GS, не заменяет его ресурс.

Неполный последний qword нельзя объявлять целым изображением: исходный SDK
усекает такой transfer. Автор принимает только полностью опубликованный
extent, с точной длиной meaningful bytes. Deferred TIM2 SDK имеет отдельный
контракт: его setup/IMAGE, DMA completion и PATH3 mask ещё принадлежат
`at1_tim2_transfer::Scope`.

## HiP без размещения в VRAM

`at1_hip_textures.hpp` владеет двумя отдельными авторами: embedded records
и TIM2 attachments. Их загрузка публикует `Upload::placement=false`.
Нативные исходные идентификаторы находятся в отдельном пространстве;
они не являются ни адресом RAM, ни адресом текстуры GS. Изображение и каждый
mip-уровень имеют собственный ID, палитра — самостоятельную часть ресурса.
Сброс таблицы обычного менеджера текстур не завершает lifetime HiP.

Исходная очередь сохраняла ссылки на изменяемые pixels. Поэтому владелец
HiP удерживает pending операции и копирует payload на исходной границе
исполнения flush. Материалы получают `image_source`, `mip_sources` и
`palette_source` от владельца, сохраняя исходные порядок и выбор материала.
Палитровый автор нормализует свой файловый layout в логические entries.
GPU receiver не создаёт для этих ресурсов placements, page revisions или
packed shadow. Неполная нативная привязка считается ошибкой, а не поводом
выбрать другой объект по совпавшему старому адресу.

## Очередь и нативный владелец

`gs.cpp::ImageUploadWork` копирует payload до возврата источнику. Обычная
упорядоченная очередь передаёт ticket на owned value. Изменение RAM после
публикации не меняет загруженное изображение. Заполнение очереди ждёт
освобождения конкретного слота; обязательная загрузка не теряется.

`native_image_resources.hpp::Registry` хранит линейные исходные samples.
Индексы отделены от палитр. Неизменившиеся meaningful bytes сохраняют
image ID и revision; изменение данных публикует новую неизменяемую revision.
DMA padding и неиспользуемый последний nibble не являются содержимым.
Освобождение удаляет текущую lookup-привязку; записанные материалы продолжают
держать прежние leases. Новый lifetime получает новый ID.

Qmap, actor и battle-body draw передают `ImageSource` непосредственно.
Материальные хвосты HSE передают ту же привязку для последующего
наследования. `PaletteSource` удерживает опубликованный банк
`descriptor+306`, порядок индексов, диапазон и завершённый source row latch.
Изменение selector после отправки не меняет ранее опубликованный материал.

`native_image_binding.hpp::Texture` объединяет image revisions, выбор
палитры, размер view и параметры расширения alpha. GPU cache декодирует эту
комбинацию один раз и загружает готовые RGBA samples. CT32 и другие форматы,
не использующие TEXA, не создают новую текстуру при изменении этого поля.
Камера и поза не входят в ресурсный ключ. Удерживаемые экземпляры сцены
сохраняют свой GPU buffer после новой загрузки или освобождения источника.
Бюджет cache общий с оставшимся packed importer; живые записанные leases
могут удерживать уже вытесненные cache entries.

`Consumer::lookup_native` выбирает HD/локализованную замену по неизменяемому
изображению и палитре. Адреса размещения и mutable CLUT не участвуют ни в
выборе, ни в ключе memo. Сохраняются совместимые имена пакетов замен и
порядок localization → native fixes → user HD; смена палитры не требует
повторного хеширования исходного изображения.

## Оставшиеся адресные потребители

`native_image_ingress.inc` содержит отдельный адаптер placement для авторов,
которые ещё обращаются по адресу GS. Полная исходная загрузка сначала
становится нативным ресурсом. Только реальный адресный reader, частичная
запись, overlap с поверхностью, copy/readback или сохранение packed состояния
материализуют необходимые исходные bytes. Прежние leases остаются неизменными.

Palette inheritance сохраняет все 512 entries и validity mask. Если
адресному потребителю нужен текущий CLUT, специальная host palette запись
переносит определённые entries, сохраняя неизвестные. Она не читает VRAM и
не участвует в footprint/export оптимизациях обычных palette loads.
Материал с явным `PaletteSource` получает собственную immutable palette view
независимо от изменяемого CLUT.

Этот адаптер ещё нужен generic IMAGE, оставшимся UI/видео, alias и framebuffer
feedback и packed checkpoint. Нативный захват переходов читает SurfaceId
напрямую. Наличие нативных image IDs не
означает, что `g_vram` или GS memory model уже удалены. Их удаление требует
переноса оставшихся исходных авторов и читателей, перечисленных в
[общем контракте](../native-render-ownership.md#что-остаётся-исходным-abi).

## Сохранение и восстановление

`gpu::image_state` сохраняет текущие source keys, размеры, формат и исходные
pixel bytes. Восстановление происходит после графического checkpoint и
создаёт новые immutable revisions. Источники и материалы, чьи исходные
descriptors продолжают считаться загруженными, снова получают нативные
изображения без повторного guest upload. Удалённые lifetime не возвращаются
через адресный placement.

Основные color/depth surfaces имеют отдельного
[владельца дисплея](../presentation/native-display-resources.md). Их IDs не
являются image IDs исходных файлов.
Собственный `surface_state` сохраняет их линейные цветовые и обе depth
плоскости; packed checkpoint не восстанавливает содержимое этих ресурсов.

## Проверки

- `test_native_texture_manager.py` исполняет оригинальные retail AOT функции
  и заменённые хвосты: CPU/RAM side effects, allocator, palette banks,
  yield, retirement и отсутствие прежних graphics calls.
- `test_native_image_resources.py` проверяет lifetime, meaningful padding,
  decoded color, TEXA/AEM, palette permutation и inheritance.
- `test_scene_transport.py` проверяет реальные очереди, owned payload,
  насыщение, draw/retire ordering и неизменяемость image/palette selectors.
- `test_native_source_memory_runtime.py` сравнивает точные pixels при 1×/2×:
  color/indexed formats, palette revisions, relocation, partial uploads,
  local copy, readback и checkpoint.
- `world-native-images` в `run_native_motion_prefix_wgpu.py` использует
  source image/palette IDs при заведомо других TEX0/CBP, меняет камеру,
  пересоздаёт ресурс и восстанавливает checkpoint. Проверяются RGBA,
  integer Z, float Z и отсутствие повторного texture import от движения камеры.
- `world-source-images` проверяет семь независимо именованных mip-уровней,
  fixed/fractional LOD, CT32 и палитровые изображения, изменения payload,
  независимость от reset менеджера и восстановление после retirement.
  Эталон сравнивает RGBA, integer Z и float Z; нативная ветвь не загружает
  IMAGE/CLUT и не импортирует исходную packed-память.

Компонентные проверки устанавливают ресурсный контракт. Скорость игры и
полнота покрытия всех сцен требуют отдельного PLAYER прогона.
