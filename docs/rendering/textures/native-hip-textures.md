# Нативные текстуры HiP

Владелец — [at1_hip_textures.hpp](../../../upstream/runtime/runtime/include/at1_hip_textures.hpp).
Он принимает данные двух исходных авторов модели, сохраняет их время жизни и
передаёт изображения в очередь нативных ресурсов. Адрес исходного файла в RAM
нужен для чтения asset; адреса видеопамяти, страницы, DMA lists и CLUT slots
не определяют ресурс.

## Исходные авторы

| Семейство | Исходный callback | Подготовка | Нативные данные |
|---|---|---|---|
| Встроенные изображения | `336D70`, UID `0100000100020101` | `3364D0`, `336C30` | Последовательность записей с изображением и необязательной палитрой |
| TIM2 attachments | `33AFE8`, UID `0100000100090101` | `33AE38`, `33A4B0`, `33AA98` | Выбранная картинка TIM2, от одного до семи уровней, палитра и material selector |

[Инструментирование](../../../tools/instrument_hip_texture_units.py) входит в
resource stage. Оно проверяет исходный ELF, полные тела авторов и используемых
helper functions, статические таблицы и census callers. При первой активации
выполняется проверка исходных байтов RAM. Запись в соответствующий code/data
range сбрасывает только эту проверку через `source_memory_revision`.

Из исполняемого пути удалены генерация upload packets, выделение GS placement,
построение и submit списков обеих семей. Входы удалённых внутренних продолжений
завершаются явной ошибкой. Оригинальные callback prologue/epilogue, небольшое
выделение plugin state, lookup chunks, mode flags, обработка ошибки выделения и
освобождение plugin state сохраняются. Поля transfer-array и command-list
больше не указывают на графические структуры.

У plain author поле `record+12` читается до записи A+D register word в
`record+8`. Эта запись очищает `record+12` до второго чтения в switch.
Поэтому ненулевой исходный selector повторно выбирает предыдущий material,
после чего заменяет его **базовое изображение**. Недостижимые mip branches
этого switch не превращаются в новое поведение. Настоящие mip levels
предоставляет TIM2 author.

## Идентичность и материал

Каждая новая инициализация получает lifetime, а каждое изображение — отдельный
монотонный ID из пространства `0xC8…`. Палитра имеет собственный image resource
с `part=1`; mip levels имеют отдельные IDs. Повторное использование того же
адреса source record или plugin state создаёт новое время жизни.

`WorldMaterial.image_source`, `palette_source` и `mip_sources[6]` передают
владельцев непосредственно renderer. Связь между исходным material record и
этими IDs хранится отдельно от его sampling parameters. При неизменных байтах
material новое время жизни всё равно создаёт новую material revision.
Сохранённый draw продолжает удерживать прежнюю immutable material.

TIM2 author переносит исходные PSM, TW/TH, MXL и MMIN в material sampling
parameters. Адреса MIPTBP не нужны для поиска уровней. Чтение plain material
record также больше не требует предварительно записанного A+D descriptor.

## Порядок чтения данных

Исходный `32F710` создаёт REF на payload, поэтому данные могли измениться между
инициализацией, callback mode 3 и отправкой изображения. Нативный owner
сохраняет typed pending request и читает payload через
`hip_textures::flush(Cpu&)` в тех же исходных границах. Пять вызовов в
`at1_scene_lists.hpp` и `hip_scene::submission` обращаются к нему напрямую.
Receiver синхронно копирует samples в собственный queue payload, прежде чем
туда поступят следующие World draw. SDK queue, packet cursor и его
продолжения start/wait удалены вместе с графическим allocator.

Если callback mode 4 завершает время жизни до flush, его уже ожидающие данные
сохраняются до освобождения исходного asset. Последующий flush публикует эти
значения и retirement в исходном порядке. Новый asset по тому же адресу не
может изменить ожидающий или уже записанный draw старого asset.

TIM2 picture selector `33B360` заменяет только payload references. Он сохраняет
IDs и требует совпадения исходной формы изображений и палитры, поскольку
оригинальная функция также не изменяет upload setup и material sampler.
Изменение указателя TIM2 attachment через `33B238` остаётся обычной записью
исходной модели; выбор picture применяет новый указатель в прежний момент.

## Палитры и границы покрытия

Нативный owner нормализует исходные цвета в логический порядок palette entries.
Для embedded family он учитывает прямоугольник palette payload. Для TIM2
воспроизводятся обе ветви автора: whole rectangles шириной 16 и полосы 8×2.
Нормализация учитывает перестановку индексов CSM1 и оставляет самостоятельную
immutable палитру. Повторное содержимое не меняет принятую renderer revision.

Покрытие должно следовать реальному исходному transfer. `33A1E8` использует
`floor(bytes/16)`, поэтому неполный прямоугольник не становится полным нативным
изображением. Для частичной палитры сохраняется доказанный непрерывный диапазон
entries; чтение неинициализированного entry отклоняется точным decoder.
Неподдержанная или неоднозначная форма не восстанавливается чтением общей VRAM.

CSM2 и переинтерпретация palette storage требуют собственного проверенного
автора. Этот owner не выводит их из случайного совпадения graphics addresses.
Палитра отсутствующего indexed asset также не заимствуется из последнего
глобального CLUT slot.

## Сохранение и восстановление

`hip_textures::source_state` входит в production machine state перед
состоянием renderer. Сохраняются активные asset lifetimes, material
bindings, mip sources, ordered pending requests и уже удержанные payloads
завершившихся lifetimes. Renderer отдельно восстанавливает immutable images.
RAM replacement не требует повторной инициализации модели. Только замена ELF
очищает source registry; allocator IDs не откатывается ни при reset, ни при
загрузке более раннего checkpoint.

## Проверки

[test_native_hip_textures.py](../../../tests/rendering/textures/test_native_hip_textures.py)
исполняет извлечённые из pinned raw AOT callbacks, upload builders и picture
selectors. Oracle читает их настоящие REF rectangles и payloads на flush;
контролируемая граница заменяет только allocator, SDK list storage и transport.
Результат сравнивается с штатными нативными source replacements.

Проверяются прямые и индексные форматы embedded family, TIM2 image types 1–5,
mips и исходная фильтрация, ветви palette layout, поздняя мутация payload,
one-shot mode, material inheritance, повторное использование source allocation,
retirement до flush, сохранение pending requests и invalidation source proofs.
Проверка настоящего `hip_scene::submission` подтверждает публикацию ожидающих
изображений перед draw, сохранение ABI и отсутствие обращения к прежнему SDK
даже при ненулевых старых полях RAM. Проверка модели восстанавливает источник
в новой эпохе, сравнивает геометрию и параметры следующего draw и проверяет
новое время жизни ресурса.
Отдельный [runtime state test](../../../tests/runtime/test_native_state_layout.py)
исполняет настоящий production state writer/restore.

Эти component проверки не заменяют PLAYER-прогон с полным набором retail
моделей и не являются измерением ускорения Виолы. Общий статус удаления GS
memory model описан в [native render ownership](../native-render-ownership.md).
