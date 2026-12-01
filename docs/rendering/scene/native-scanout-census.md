# Выбор нативного источника показа

## Владение и порядок

`post_present` фиксирует source frame и aspect. `gs::present` передаёт
именованный ColorId в `DisplaySource`. `gpu::seal_pc_scene` вызывает
`hw::scene_picture`, затем удерживает его immutable texture через
`scene_seal_texture`. Изображение выбирается после предшествующих writers
и до следующей изменяющей его записи.

Дисплей владеет двумя ColorId и общей DepthId. Частично записанный банк B
не заменяет завершённый A. Если читатель удерживает A, следующая запись
создаёт отдельную version. Alias определяется явной identity ресурса;
равенство FRAME/TEX0 адресов не даёт прав читать чужой цвет.

`SceneDisplay` содержит ColorId, логические размеры, source frame,
смещение, field и overlay признаки. Физических баз памяти, pitch,
признаков прежнего растра и movie-specific target в нём нет.

`encode_picture`, UI, capture и pointer получают тот же source token и
фактический fitted viewport. `present_again` повторяет blit удержанного
источника. Он не потребляет новый игровой draw и не выдаёт повторный ACK
за новый source. Отсутствующий обязательный owner вызывает ошибку.

## Изображения и промежуточные поверхности

RGB24 background update пишет только RGB именованного назначения;
alpha, integer Z и hardware depth сохраняются. Source image publication
передаёт linear payload и immutable palette. Копирование и self-feedback
удерживают конкретную версию после предыдущих записей. Прямой CPU capture
читает нативную поверхность в исходном порядке.

CT16 и CT16S сохраняют отдельные material semantics. Группировка эффектов
не пересекает запись читаемого source, смену material или destination read.
Физические страницы, shadow memory, packed export и fallback renderer
удалены. Общий контракт описан в
[документе о времени жизни](native-resource-lifetimes.md).

<a id="ct16-наблюдавшийся-producer-не-допуск-по-номеру-кадра"></a>
### CT16: граница производителя

Допуск определяется исходным writer, reader, форматом, coverage и lifetime.
Номер кадра, совпадение draw bytes или прежний адрес CT16 не идентифицируют
содержимое. Исходные UV, TEXA, blending и depth сохраняет потребитель
явно переданного image либо SurfaceId.

## Как проверить

- В одном изолированном запуске сопоставьте `--scene-audit FIRST,LAST`
  и `--present-frame` для соседних источников. Используйте анализатор
  `tools/summarize_pc_scene_audit.py` из той же ревизии.
- Проверяйте ColorId/generation, порядок writers/readers, layout, source
  token и fitted. Пропавший отдельный слой требует проверки
  [владельца геометрии](../widescreen/native-scene-side-clip.md).
- `tests/rendering/presentation/run_native_motion_prefix_wgpu.py` проверяет
  hold-A/build-B/flip, copy, feedback, capture и resize;
  `tests/run_scene_texture_seal_wgpu.py` — retained color и depth;
  `tests/rendering/resources/test_native_resource_runtime.py` — полный
  native runtime, pixels, palettes, lifetime и отказ без owner.
- В PLAYER проверьте титул → Новая игра, System Preview/Keep/Cancel,
  вход/выход FMV, бой → поле, 16:9 и 4:3. Сопоставьте pixels и present ACK.
  [Тайминг](../presentation/presentation-timing.md) измеряйте отдельно.

Компонентный renderer test не доказывает физический показ, плавность
кампании или Windows performance. Для этих выводов нужен PLAYER-прогон.
