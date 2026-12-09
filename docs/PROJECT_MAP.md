# Карта Ar tonelico Native Remaster

| Подсистема | Где начинается работа |
|---|---|
| Запуск и настройки | [Вход Windows](../native/port_launcher.cpp) выбирает установку, язык и настройки. [Host](../upstream/runtime/host/main.cpp) запускает игровую сессию |
| Игровая логика | [EE-транслятор](../upstream/runtime/recomp/main.cpp), [порядок преобразований](../tools/build_windows.py), [запуск и сохранение состояния](../upstream/runtime/runtime/src/system.cpp) |
| Публикация мира и время | [Команды мира](../upstream/runtime/runtime/src/render/source/world.cpp), [исходный кадр](../upstream/runtime/runtime/src/render/source/presentation.cpp), [часы визуальной сцены](../upstream/runtime/host/visual_clock.hpp), [контракт показа](rendering/presentation/presentation-timing.md) |
| Рендеринг | [Команды сцены](../upstream/runtime/runtime/src/render/source), [запись GPU](../upstream/runtime/runtime/src/render/gpu/scene), [подготовка и показ кадра](../upstream/runtime/runtime/src/render/gpu/display), [очередь Vulkan](../upstream/runtime/engine/vulkan/src/commands/queue.rs) |
| Ресурсы | [Импорт установленных компонентов](../tools/build_component_data.py), [игровой доступ к файлам](runtime/native-file-io.md) |
| Управление и интерфейс | [Окно SDL](../upstream/runtime/host/window.cpp), [события ввода](input/core/native-input-events.md), [разметка интерфейса](ui/ui-authoring.md) |
| Текст и звук | [Редактирование реплик](../localization/EDITABLE_DIALOGUE.md), [текстурные надписи](localization/editing-texture-labels.md), [звуковые подсистемы](audio/README.md) |
| Проверка и поставка | [Компоненты и AOT](testing/portable-validation.md), [Windows PLAYER](testing/native-player-baseline.md), [упаковка](build/portable-package.md) |

## Где находится реализация

| Каталог | Ответственность |
|---|---|
| [`render/source`](../upstream/runtime/runtime/src/render/source) | `world` публикует и принимает упорядоченные команды мира; `screen` собирает экранные примитивы; `material` ведёт привязки материалов и поверхностей. `ui` владеет очередью интерфейса и хранением растров, `capture` — квитанциями захвата, `presentation` — публикацией исходного кадра, `checkpoint` — сохранением и восстановлением. |
| [`render/gpu/scene`](../upstream/runtime/runtime/src/render/gpu/scene) | GPU-ресурсы сцены, материалы, World/Screen/Canvas, история визуальных состояний и запись проходов. `hwdraw.cpp` оставляет вход и завершение подсистемы. |
| [`render/gpu/display`](../upstream/runtime/runtime/src/render/gpu/display) | Устройство, загрузка изображений, исходные команды, сохранённый кадр, слои интерфейса, захват, отправка и показ. |
| [`host/window`](../upstream/runtime/host/window) | SDL-ввод и привязки, аудиоустройство, настройки, быстрое меню, планирование показа и диагностика. `window.cpp` связывает жизненный цикл окна и сессии. |
| [`native/input/desktop`](../native/input/desktop) | Единый координатор мыши: жизненный цикл ввода, меню, дополнительные экраны, поле, бой, инвентарь, действия и привязка к показанному изображению. |
| [`native/ui/text`](../native/ui/text) | Каталог переводов, исходные строки, составные сообщения, перенос текста, подписи, шрифты и диалоги. `at1_ui_text.cpp` маршрутизирует наблюдения игрового кода. |

`renderer.cpp` управляет жизненным циклом рендерера и диспетчеризует очередь.
Приватные заголовки остаются рядом с реализацией; внешние потребители используют
`renderer.hpp`, `gpu.hpp`, `hwdraw.hpp`, `window.hpp`, `input/desktop/coordinator.hpp`
и `at1_ui_text.hpp`.

## Контракты между владельцами

| Последовательность | Что сохраняется |
|---|---|
| Retail ELF → AOT → SOURCE / PLAYER | [Native compiler](../tools/native_compilation.py) один раз допускает raw-каталог по ELF и квитанции translator, затем выполняет `NATIVE_STAGES`. [Compilation](../tools/aot_stage.py) удерживает исходные байты, текущий результат и метаданные всех преобразований; `write` публикует только итоговый каталог с `at1-native-compilation.json`. Windows, CI, SOURCE и PLAYER используют этот продукт и одну проверку его происхождения. [Кэш](../tools/build_workspace.py) сохраняет изменения файлов для того же перехода; попадание и пересчёт не создают промежуточных деревьев. [Проверка AOT](testing/portable-validation.md) |
| EE ↔ IOP | `sync_iop` продвигает IOP по истекшим циклам EE. SIF, DMA и IRQ сохраняют порядок. При маске IRQ DMA/SPU идут дальше, программные события ждут снятия маски. [Файлы и состояние IOP](runtime/native-file-io.md) |
| Установка → RPK reader | Запрос удерживает версию установки до публикации. Читатели одного члена делят результат. LRU меняется под короткой блокировкой; потребители удерживают собственные байты. [Компоненты](content/resources/component-data-format.md) |
| Имя файла → IOP / звук / видео | [Layout](../native/at1_game_data_layout.cpp) владеет единственным допущенным каталогом имён и геометрии файлов. `disc` добавляет поколение установки; отдельного индекса или повторной проверки каталога у него нет. [NativeFile](../upstream/runtime/runtime/include/ps2/native_file.hpp) удерживает конкретный файл и хранилище; дескриптор IOP хранит этот источник и свой курсор. Чтение не разрешает имя или ordinal заново. Проверка поколения перед публикацией остаётся у потребителя. [Файловый ввод](runtime/native-file-io.md) |
| Пакет ресурсов → выдача игре / происхождение текстуры | [Package](../native/at1_resource_package.cpp) допускает один неизменяемый [SourceCatalog](../native/at1_resource_identity.hpp). EE и GPU используют те же записи и диапазоны TIM2. Имя декодированного файла выводится из проверенного имени исходника, размер — из удерживаемых байтов. Публикация каталога не создаёт вторую модель ресурсов; смена пакета не изменяет ранее выданные записи. |
| AFS → SPU2 → устройство | Голоса независимо запрашивают архив, префетч удерживает диапазоны, SoundPipe доставляет готовые PCM блоки. [Владельцы звука](audio/README.md) |
| EE → FIFO → сцена | Маркер хранит эпоху, время, токен, камеру и HUD. FIFO удерживает leases и порядок публикации. Геометрия принадлежит своему владельцу, UV и World draw читают её в исходном порядке. [Графические контракты](rendering/native-render-ownership.md) |
| Авторский World draw → интерполяция → GPU | [WorldDraw](../upstream/runtime/runtime/include/at1_scene_source.hpp) владеет ресурсами и каналами движения. [Сэмплер](../upstream/runtime/runtime/include/at1_visual_state.hpp) возвращает численные позу, камеру и деформацию; он не создаёт новую авторскую команду со скопированными привязками. Запись GPU и проверка повторного использования читают те же значения позы, а геометрию и материал берут у выбранного исходного объекта. |
| Сцена → выбранное изображение → Present | [VisualSceneOutput](../upstream/runtime/runtime/src/render/gpu/visual_scene_output.hpp) владеет исходным изображением, доказательством его повторного использования и выходными слотами. Он возвращает один результат с пикселями, камерой, изменённой областью и квитанцией отправки. Композитор не выбирает источник через скрытые глобальные состояния. Seal исходного банка сохраняется до приёма отправки; выходной слот переиспользуется по завершённому GPU fence. |
| Материал → передача сцены → освобождение текстуры → остановка GPU | [Кэш исходных дескрипторов](../upstream/runtime/runtime/src/render/gpu/scene/bindings.cpp) один для записи, передачи сцены и освобождения ресурсов. Эти операции обращаются к тому же владельцу из разных единиц компиляции. Явный shutdown очищает заполненный кэш до освобождения устройства; уже отправленные команды удерживают собственные ссылки. |
| Боевая подпись → исходный draw → сцена / HUD | [Источник подписи](../native/at1_texture_labels.cpp) выбирает оформление и удерживает конкретный оригинальный ресурс. [CaptionPaint](../upstream/runtime/runtime/include/at1_screen_source.hpp) передаёт этот выбор вместе с draw; GPU проверяет фактические индексы и зафиксированную палитру. Растер подписи и файловые замены используют общие [неизменяемые пиксели](../native/at1_image_data.hpp). Выбор языка, подписи и каталога не повторяется в GPU; исходные правила фильтрации, прозрачности и приоритета оформления сохраняются. |
| Спрайт / подпись → HUD → композитор | [Hud](../native/at1_ui_canvas.hpp) проверяет и кодирует новое изображение при добавлении, хранит готовый `window_ui::Packet` и передаёт тот же формат композитору. Принятые пиксели неизменяемы; отказ оставляет прежний пакет. GPU-пул и удержание ресурсов до завершения submission принадлежат [display](../upstream/runtime/runtime/src/render/gpu/display/README.md). |
| Запись → GPU → WSI → ввод | Encoder удерживает ресурсы до точной submission, WSI ведёт drawable, ввод получает геометрию успешно представленного изображения. [Тайминг показа](rendering/presentation/presentation-timing.md) |
| Меню → геометрия показанного кадра → действие | Очередь подтверждений и геометрия делят один неизменяемый `MenuActions` в [координаторе](../native/input/desktop/presentation.cpp). ACK использует именно показанное изображение; преобразование viewport применяется к потребляемому снимку действия. Новая публикация не меняет действия уже показанного меню. |
| PC Settings → текст / геометрия / действие | [Host Session](../upstream/runtime/host/settings.hpp) публикует типизированные значения и результаты операций. [Подготовленная страница](../native/at1_system_menu.cpp) удерживает один снимок для локализации, отрисовки и управления. [Модель](../native/at1_pc_settings_model.hpp) удерживает готовые Unicode-строки из значений и выбранного каталога. [Нативная сцена](../native/at1_pc_settings_scene.hpp) задаёт спрайты и геометрию без гостевого дерева виджетов и строк. Отсчёт предпросмотра и откат принадлежат Session. |

Сопоставляйте метку перед FIFO, таймстампы GPU, возврат Present и событие
дисплея как отдельные границы. [Замеры PLAYER](testing/native-player-baseline.md).
